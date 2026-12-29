/**
 * @file WorkflowCommand.cpp
 * @brief workflow 서브커맨드 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/WorkflowCommand.h"

#include "cli/CliOptions.h"
#include "cli/FileIO.h"
#include "cli/SchemaPath.h"
#include "cli/SourceRunner.h"
#include "cli/WorkflowLock.h"
#include "cli/WorkflowPolicy.h"
#include "cli/WorkflowQualitative.h"
#include "evaluator/Builtin.h"
#include "korean_ir/Disambiguator.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/KoreanIRCompiler.h"
#include "korean_ir/QualitativeRuntime.h"
#include <cstddef>
#include <exception>
#include <fstream>
#include <ios>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace kingsejong {
namespace cli {

namespace {

void printWorkflowHelp()
{
    std::cout << "사용법: kingsejong workflow [옵션] <파일.md> [인자...]\n";
    std::cout << "\n";
    std::cout << "옵션:\n";
    std::cout << "  -h, --help                          이 도움말 메시지 출력\n";
    std::cout << "  --schema 경로                       도메인 스키마 JSON 파일 경로 지정\n";
    std::cout << "  --emit-ksj                          컴파일된 KingSejong 코드를 실행하지 않고 출력\n";
    std::cout << "  --emit-sourcemap 경로               컴파일 성공 시 KSJ-Markdown 소스맵 JSON 저장\n";
    std::cout << "  --trace-workflow                    조건 미충족 시 결정적 경고 로그 훅 삽입\n";
    std::cout << "  --lock 경로                         SHA-256 결정적 잠금 파일 생성\n";
    std::cout << "  --verify-lock 경로                  원본 SHA-256 을 잠금 파일과 검증한 뒤 실행\n";
    std::cout << "  --disambiguate                      모호성 오류 시 후보 JSON 을 stdout 에 출력\n";
    std::cout << "  --approve-candidate ID              모호성 후보 ID 를 승인하여 --lock 에 저장\n";
    std::cout << "  --allow-qualitative                 Layer 3 비결정적 판단(`판단한다`) 실행 허용\n";
    std::cout << "  --mock-qualitative                  오프라인 MockQualitativeProvider 활성화\n";
    std::cout << "  --mock-qualitative-result 값        모의 판단 기본 결과 (참|거짓|true|false)\n";
    std::cout << "  --mock-qualitative-fail 문자열      해당 부분 문자열 포함 프롬프트에서 모의 실패 유발\n";
    std::cout << "  --max-qualitative-calls N           실행당 최대 `판단한다` 호출 횟수 (0 이상 정수)\n";
    std::cout << "  --allow-domain 도메인               허용할 외부 판단 도메인 추가 (여러 번 지정 가능)\n";
    std::cout << "  --qualitative-url URL               외부 판단 공급자 URL 지정\n";
    std::cout << "  --qualitative-snapshot 경로         실패 스냅샷 JSON 저장 경로 지정\n";
    std::cout << "  --vm                                바이트코드 VM 으로 실행\n";
    std::cout << "  --sandbox                           샌드박스 모드 적용\n";
    std::cout << "  --untrusted                         비신뢰 모드 적용\n";
    std::cout << "  --allow-path 경로                   샌드박스 추가 허용 경로 (여러 번 지정 가능)\n";
    std::cout << "  --max-time 초                       실행 시간 한도 (1 이상의 정수 초)\n";
}

bool parseNonNegativeInt(const std::string& text, int& outValue)
{
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos)
    {
        return false;
    }
    const long long parsed = std::stoll(text);
    if (parsed < 0 || parsed > 1000000000LL)
    {
        return false;
    }
    outValue = static_cast<int>(parsed);
    return true;
}

bool parseMockVerdict(const std::string& text, bool& outVerdict)
{
    if (text == "참" || text == "true")
    {
        outVerdict = true;
        return true;
    }
    if (text == "거짓" || text == "false")
    {
        outVerdict = false;
        return true;
    }
    return false;
}

} // namespace

int runWorkflow(int argc, char* argv[])
{
    using kingsejong::korean_ir::CompileOutcome;
    using kingsejong::korean_ir::CompileResult;
    using kingsejong::korean_ir::Disambiguator;
    using kingsejong::korean_ir::DomainSchema;
    using kingsejong::korean_ir::KoreanIRCompiler;
    using kingsejong::korean_ir::QualitativeRuntime;
    using kingsejong::korean_ir::lockEntryFromJson;
    using kingsejong::korean_ir::outcomeToString;

    std::vector<std::string> args;
    if (argc > 2)
    {
        args.assign(argv + 2, argv + argc);
    }

    std::string filename;
    std::vector<std::string> programArgs;
    std::string schemaPath;
    bool hasSchema = false;
    std::string lockPath;
    bool hasLock = false;
    std::string verifyLockPath;
    bool hasVerifyLock = false;
    bool emitKsj = false;
    std::string emitSourcemapPath;
    bool hasEmitSourcemap = false;
    bool traceWorkflow = false;
    bool disambiguate = false;
    std::string approveCandidateId;
    bool hasApproveCandidate = false;
    bool allowQualitative = false;
    bool useMockQualitative = false;
    bool mockVerdict = true;
    bool hasMockVerdict = false;
    std::string mockFailSubstr;
    bool hasMockFail = false;
    int maxQualitativeCalls = 10;
    bool hasMaxQualitativeCalls = false;
    std::vector<std::string> allowedDomains;
    std::string qualitativeUrl;
    std::string qualitativeSnapshot;
    bool vmMode = false;
    std::string securityMode;
    std::vector<std::string> allowPaths;
    long long maxTimeSeconds = -1;

    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string& arg = args[i];

        if (arg == "--" && !filename.empty())
        {
            programArgs.insert(programArgs.end(), args.begin() + static_cast<std::ptrdiff_t>(i) + 1, args.end());
            break;
        }

        if (arg == "-h" || arg == "--help")
        {
            printWorkflowHelp();
            return 0;
        }
        if (arg == "--schema")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --schema 뒤에 스키마 파일 경로가 필요합니다.\n";
                return 1;
            }
            schemaPath = args[++i];
            hasSchema = true;
        }
        else if (arg == "--emit-ksj")
        {
            emitKsj = true;
        }
        else if (arg == "--emit-sourcemap")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --emit-sourcemap 뒤에 출력 파일 경로가 필요합니다.\n";
                return 1;
            }
            emitSourcemapPath = args[++i];
            hasEmitSourcemap = true;
        }
        else if (arg == "--trace-workflow")
        {
            traceWorkflow = true;
        }
        else if (arg == "--lock")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --lock 뒤에 잠금 파일 경로가 필요합니다.\n";
                return 1;
            }
            lockPath = args[++i];
            hasLock = true;
        }
        else if (arg == "--verify-lock")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --verify-lock 뒤에 잠금 파일 경로가 필요합니다.\n";
                return 1;
            }
            verifyLockPath = args[++i];
            hasVerifyLock = true;
        }
        else if (arg == "--disambiguate")
        {
            disambiguate = true;
        }
        else if (arg == "--approve-candidate")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --approve-candidate 뒤에 후보 ID가 필요합니다.\n";
                return 1;
            }
            approveCandidateId = args[++i];
            hasApproveCandidate = true;
        }
        else if (arg == "--allow-qualitative")
        {
            allowQualitative = true;
        }
        else if (arg == "--mock-qualitative")
        {
            useMockQualitative = true;
        }
        else if (arg == "--mock-qualitative-result")
        {
            if (i + 1 >= args.size() || !parseMockVerdict(args[i + 1], mockVerdict))
            {
                std::cerr << "에러: --mock-qualitative-result 뒤에 참|거짓|true|false 중 하나가 필요합니다.\n";
                return 1;
            }
            ++i;
            hasMockVerdict = true;
            useMockQualitative = true;
        }
        else if (arg == "--mock-qualitative-fail")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --mock-qualitative-fail 뒤에 실패 유발 문자열이 필요합니다.\n";
                return 1;
            }
            mockFailSubstr = args[++i];
            hasMockFail = true;
            useMockQualitative = true;
        }
        else if (arg == "--max-qualitative-calls")
        {
            if (i + 1 >= args.size() || !parseNonNegativeInt(args[i + 1], maxQualitativeCalls))
            {
                std::cerr << "에러: --max-qualitative-calls 뒤에 0 이상의 정수가 필요합니다.\n";
                return 1;
            }
            ++i;
            hasMaxQualitativeCalls = true;
        }
        else if (arg == "--allow-domain")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --allow-domain 뒤에 도메인이 필요합니다.\n";
                return 1;
            }
            allowedDomains.push_back(args[++i]);
        }
        else if (arg == "--qualitative-url")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --qualitative-url 뒤에 URL 이 필요합니다.\n";
                return 1;
            }
            qualitativeUrl = args[++i];
        }
        else if (arg == "--qualitative-snapshot")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --qualitative-snapshot 뒤에 스냅샷 파일 경로가 필요합니다.\n";
                return 1;
            }
            qualitativeSnapshot = args[++i];
        }
        else if (arg == "--vm")
        {
            vmMode = true;
        }
        else if (arg == "--sandbox")
        {
            securityMode = "sandbox";
        }
        else if (arg == "--untrusted")
        {
            securityMode = "untrusted";
        }
        else if (arg == "--allow-path")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --allow-path 뒤에 경로가 필요합니다.\n";
                return 1;
            }
            allowPaths.push_back(args[++i]);
        }
        else if (arg == "--max-time")
        {
            if (i + 1 >= args.size() || !parsePositiveSeconds(args[i + 1], maxTimeSeconds))
            {
                std::cerr << "에러: --max-time 뒤에 1 이상의 정수 초가 필요합니다.\n";
                return 1;
            }
            ++i;
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::cerr << "에러: 알 수 없는 옵션입니다: " << arg << "\n";
            return 1;
        }
        else if (filename.empty())
        {
            filename = arg;
        }
        else
        {
            programArgs.push_back(arg);
        }
    }

    if (filename.empty())
    {
        std::cerr << "에러: 실행할 워크플로우(.md) 파일을 지정해주세요.\n";
        std::cerr << "사용법: kingsejong workflow [옵션] <파일.md> [인자...]\n";
        return 1;
    }

    if (hasLock && hasVerifyLock)
    {
        std::cerr << "에러: --lock 과 --verify-lock 은 동시에 사용할 수 없습니다.\n";
        return 1;
    }

    if (hasApproveCandidate && !hasLock)
    {
        std::cerr << "에러: --approve-candidate 는 --lock <경로> 옵션과 함께 사용해야 합니다.\n";
        return 1;
    }

    const bool hasQualitativeOptions =
        allowQualitative || useMockQualitative || hasMockVerdict || hasMockFail ||
        hasMaxQualitativeCalls || !allowedDomains.empty() || !qualitativeUrl.empty() ||
        !qualitativeSnapshot.empty();

    std::string source;
    if (!readBinaryFile(filename, source))
    {
        std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
        return 1;
    }

    if (hasVerifyLock)
    {
        std::string lockRaw;
        if (!readBinaryFile(verifyLockPath, lockRaw))
        {
            std::cerr << "에러: 잠금 파일을 찾을 수 없습니다: " << verifyLockPath << "\n";
            return 1;
        }

        nlohmann::json lockJson;
        try
        {
            lockJson = nlohmann::json::parse(lockRaw);
        }
        catch (const std::exception& e)
        {
            std::cerr << "에러: 잠금 파일 JSON 파싱에 실패했습니다 (" << verifyLockPath << "): " << e.what() << "\n";
            return 1;
        }

        const auto lock = lockEntryFromJson(lockJson);
        if (!lock.has_value())
        {
            std::cerr << "에러: 잘못된 형식의 잠금 파일입니다: " << verifyLockPath << "\n";
            return 1;
        }

        if (!KoreanIRCompiler::verifyLock(source, *lock))
        {
            std::cerr << "에러: 잠금 파일의 SHA-256 해시가 원본 문서와 일치하지 않습니다: " << filename << "\n";
            return 1;
        }

        if (!lock->deterministic && !allowQualitative)
        {
            std::cerr << "에러: 비결정적 판단(판단한다 / qualitative effect)은 --allow-qualitative 옵션 없이 실행할 수 없습니다.\n";
            return 1;
        }

        if (emitKsj)
        {
            std::cout << lock->loweredKsj << "\n";
            return 0;
        }

        applySecurityOptions(securityMode, allowPaths);
        applyExecutionLimits(true, securityMode, maxTimeSeconds);
        QualitativeRuntime::reset();
        if (hasQualitativeOptions || !lock->deterministic)
        {
            configureQualitativeRuntime(
                allowQualitative,
                useMockQualitative,
                mockVerdict,
                mockFailSubstr,
                maxQualitativeCalls,
                allowedDomains,
                qualitativeUrl,
                qualitativeSnapshot);
        }
        programArgs.insert(programArgs.begin(), filename);
        kingsejong::evaluator::Builtin::setCommandLineArguments(programArgs);
        return executeSource(lock->loweredKsj, filename, vmMode);
    }

    const std::string resolvedSchemaPath = hasSchema ? schemaPath : resolveDefaultSchemaPath();
    if (resolvedSchemaPath.empty())
    {
        std::cerr << "에러: 도메인 스키마 파일을 찾을 수 없습니다. --schema 옵션으로 지정해주세요.\n";
        return 1;
    }

    DomainSchema schema;
    try
    {
        schema = DomainSchema::loadFromFile(resolvedSchemaPath);
    }
    catch (const std::exception& e)
    {
        std::cerr << "에러: 도메인 스키마 로드에 실패했습니다 (" << resolvedSchemaPath << "): " << e.what() << "\n";
        return 1;
    }

    KoreanIRCompiler compiler(std::move(schema), traceWorkflow);
    const CompileResult res = compiler.compileDocument(source);

    if (res.outcome == CompileOutcome::AMBIGUITY_ERROR ||
        res.outcome == CompileOutcome::UNKNOWN_VERB_ERROR ||
        res.outcome == CompileOutcome::COMPILE_ERROR)
    {
        if (res.outcome == CompileOutcome::AMBIGUITY_ERROR && res.disambiguation.has_value())
        {
            if (disambiguate)
            {
                std::cout << Disambiguator::reportToJson(*res.disambiguation).dump(2) << "\n";
            }
            if (hasApproveCandidate)
            {
                const kingsejong::korean_ir::DisambiguationCandidate* matched = nullptr;
                for (const auto& cand : res.disambiguation->candidates)
                {
                    if (cand.id == approveCandidateId)
                    {
                        matched = &cand;
                        break;
                    }
                }
                if (matched == nullptr)
                {
                    std::cerr << "에러: 승인할 모호성 후보를 찾을 수 없습니다: " << approveCandidateId << "\n";
                    return 1;
                }
                const auto approvedEntry = Disambiguator::createApprovedLockEntry(
                    source, matched->previewKsj, traceWorkflow);
                if (!writeLockFile(lockPath, approvedEntry))
                {
                    return 1;
                }
                std::cout << "모호성 후보 " << matched->id << " 승인 및 잠금 파일 저장 완료: " << lockPath << "\n";
                return 0;
            }
        }
        else if (hasApproveCandidate)
        {
            std::cerr << "에러: 승인할 모호성 후보 리포트가 존재하지 않습니다.\n";
            return 1;
        }

        std::cerr << "에러 [" << outcomeToString(res.outcome) << "]:\n";
        for (const auto& err : res.errors)
        {
            std::cerr << "  " << err << "\n";
        }
        return 1;
    }

    if (res.outcome == CompileOutcome::QUALITATIVE_EFFECT && !allowQualitative)
    {
        std::cerr << "에러: 비결정적 판단(판단한다 / qualitative effect)은 --allow-qualitative 옵션 없이 실행할 수 없습니다.\n";
        return 1;
    }

    if (hasEmitSourcemap)
    {
        std::ofstream smOut(emitSourcemapPath, std::ios::binary | std::ios::trunc);
        if (!smOut.is_open())
        {
            std::cerr << "에러: 소스맵 파일을 쓸 수 없습니다: " << emitSourcemapPath << "\n";
            return 1;
        }
        smOut << res.sourceMap.toJson().dump(2) << "\n";
        smOut.flush();
        if (!smOut.good())
        {
            std::cerr << "에러: 소스맵 파일 쓰기에 실패했습니다: " << emitSourcemapPath << "\n";
            return 1;
        }
    }

    if (res.outcome == CompileOutcome::IGNORED_PROSE)
    {
        return 0;
    }

    if (hasLock)
    {
        if (!res.lockEntry.has_value())
        {
            std::cerr << "에러: 잠금 파일 데이터를 생성하지 못했습니다.\n";
            return 1;
        }
        if (!writeLockFile(lockPath, *res.lockEntry))
        {
            return 1;
        }
    }

    if (emitKsj)
    {
        std::cout << res.ksjCode << "\n";
        return 0;
    }

    applySecurityOptions(securityMode, allowPaths);
    applyWorkflowConstraints(res.constraints);
    applyExecutionLimits(true, securityMode, maxTimeSeconds);
    QualitativeRuntime::reset();
    if (hasQualitativeOptions || res.outcome == CompileOutcome::QUALITATIVE_EFFECT)
    {
        configureQualitativeRuntime(
            allowQualitative,
            useMockQualitative,
            mockVerdict,
            mockFailSubstr,
            maxQualitativeCalls,
            allowedDomains,
            qualitativeUrl,
            qualitativeSnapshot);
    }
    programArgs.insert(programArgs.begin(), filename);
    kingsejong::evaluator::Builtin::setCommandLineArguments(programArgs);
    return executeSource(res.ksjCode, filename, vmMode, &res.sourceMap);
}

} // namespace cli
} // namespace kingsejong
