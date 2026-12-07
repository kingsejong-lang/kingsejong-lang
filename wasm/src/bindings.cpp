/**
 * @file bindings.cpp
 * @brief KingSejong 언어 WebAssembly JavaScript 바인딩
 * @author KingSejong Team
 * @date 2025-11-14
 *
 * Emscripten embind를 사용하여 JavaScript에서 호출 가능한 API를 제공합니다.
 */

#include <emscripten/bind.h>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>

#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "evaluator/Evaluator.h"
#include "runtime/Environment.h"
#include "evaluator/Builtin.h"
#include "bytecode/Chunk.h"
#include "bytecode/Compiler.h"
#include "bytecode/VM.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/KoreanIRCompiler.h"
#include "korean_ir/Disambiguator.h"
#include "security/SecurityManager.h"
#include "security/NetworkSecurityManager.h"
#include "common/ExecutionLimits.h"
#include "error/Error.h"
#include <nlohmann/json.hpp>

using namespace emscripten;
using namespace kingsejong;

/**
 * @class KingSejongInterpreter
 * @brief WebAssembly용 KingSejong 인터프리터 래퍼
 *
 * JavaScript에서 사용하기 쉽도록 AST 평가기, 바이트코드 VM, Korean IR 컴파일러를 캡슐화합니다.
 */
class KingSejongInterpreter {
public:
    /**
     * @brief 인터프리터 생성자
     *
     * 전역 환경을 초기화하고 내장 함수를 등록한 뒤 브라우저 샌드박스 보안 정책을 적용합니다.
     */
    KingSejongInterpreter()
        : env_(std::make_shared<evaluator::Environment>())
    {
        evaluator::Builtin::registerAllBuiltins();
        applyBrowserSandboxPolicy();
    }

    /**
     * @brief 코드를 AST 평가기로 실행하고 결과를 반환
     * @param code KingSejong 소스 코드
     * @return 실행 결과 또는 에러 메시지
     *
     * 코드를 파싱하고 평가한 후 결과를 문자열로 반환합니다.
     * 에러 발생 시 "ERROR: " 접두사와 함께 에러 메시지를 반환합니다.
     */
    std::string evaluate(const std::string& code) {
        try {
            std::string parseError;
            auto program = parseProgramOrError(code, parseError);
            if (!program) {
                return parseError;
            }

            // 출력()은 std::cout에, 오류_출력()은 std::cerr에 쓰므로 실행 중 둘 다 가로챈다.
            evaluator::Value result;
            StreamCapture capture;
            {
                evaluator::Evaluator evaluator(env_);
                result = evaluator.eval(program.get());
            }
            return capture.formatResult(result);

        } catch (const std::exception& e) {
            return std::string("ERROR: ") + e.what();
        }
    }

    /**
     * @brief 코드를 바이트코드 VM으로 컴파일·실행하고 결과를 반환
     * @param code KingSejong 소스 코드
     * @return 실행 결과 또는 에러 메시지
     *
     * 파싱, 바이트코드 컴파일, VM 실행을 수행하고 표준 출력과 최상위 스택 값을 반환합니다.
     */
    std::string evaluateVm(const std::string& code) {
        try {
            std::string parseError;
            auto program = parseProgramOrError(code, parseError);
            if (!program) {
                return parseError;
            }

            bytecode::Chunk chunk;
            bytecode::Compiler compiler;
            if (!compiler.compile(program.get(), &chunk)) {
                std::ostringstream oss;
                oss << "바이트코드 컴파일 오류:\n";
                for (const auto& err : compiler.errors()) {
                    oss << err << "\n";
                }
                return "ERROR: " + oss.str();
            }

            bytecode::VM vm;
            bytecode::VMResult vmRes = bytecode::VMResult::OK;
            {
                StreamCapture capture;
                vmRes = vm.run(&chunk);
                if (vmRes == bytecode::VMResult::OK || vmRes == bytecode::VMResult::HALT) {
                    return capture.formatResult(vm.top());
                }
            }

            if (vm.lastError() != nullptr) {
                return "ERROR: " + std::string(vm.lastError()->what());
            }
            return "ERROR: VM 실행 오류가 발생했습니다.";

        } catch (const std::exception& e) {
            return std::string("ERROR: ") + e.what();
        }
    }

    /**
     * @brief 한국어 마크다운 워크플로우를 컴파일하여 결과 JSON 문자열을 반환
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열 (비어 있으면 내장 최소 스키마 사용)
     * @return 컴파일 결과, 진단, 제약, 중의성 후보를 담은 JSON 문자열
     *
     * 파일시스템 없이 인메모리 스키마만으로 워크플로우를 컴파일합니다.
     */
    std::string compileWorkflow(const std::string& markdown, const std::string& schemaJson) {
        try {
            korean_ir::DomainSchema schema = loadSchemaFromString(schemaJson);
            korean_ir::KoreanIRCompiler compiler(std::move(schema));
            const korean_ir::CompileResult res = compiler.compileDocument(markdown);

            nlohmann::json diagnosticsJson = nlohmann::json::array();
            for (const auto& d : res.diagnostics) {
                diagnosticsJson.push_back({
                    {"md_line", d.mdLine},
                    {"md_col_start", d.mdColStart},
                    {"md_col_end", d.mdColEnd},
                    {"severity", d.severity},
                    {"code", d.code},
                    {"message", d.message}
                });
            }

            nlohmann::json constraintsJson = nlohmann::json::array();
            for (const auto& c : res.constraints) {
                constraintsJson.push_back({
                    {"kind", c.kind},
                    {"target", c.target},
                    {"verb", c.verb},
                    {"raw_sentence", c.rawSentence},
                    {"md_line", c.mdLine}
                });
            }

            nlohmann::json result{
                {"outcome", korean_ir::outcomeToString(res.outcome)},
                {"ksj_code", res.ksjCode},
                {"errors", res.errors},
                {"warnings", res.warnings},
                {"source_map", res.sourceMap.toJson()},
                {"diagnostics", std::move(diagnosticsJson)},
                {"constraints", std::move(constraintsJson)},
                {"disambiguation", res.disambiguation.has_value()
                    ? korean_ir::Disambiguator::reportToJson(*res.disambiguation)
                    : nlohmann::json(nullptr)}
            };
            return result.dump();
        } catch (const std::exception& e) {
            nlohmann::json errJson{
                {"outcome", "COMPILE_ERROR"},
                {"ksj_code", ""},
                {"errors", nlohmann::json::array({std::string("스키마/컴파일 오류: ") + e.what()})},
                {"warnings", nlohmann::json::array()},
                {"source_map", nlohmann::json{{"version", "1.0"}, {"mappings", nlohmann::json::array()}}},
                {"diagnostics", nlohmann::json::array()},
                {"constraints", nlohmann::json::array()},
                {"disambiguation", nullptr}
            };
            return errJson.dump();
        }
    }

    /**
     * @brief 한국어 마크다운 워크플로우를 컴파일하고 AST 평가기로 결정적 실행
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열 (비어 있으면 내장 최소 스키마 사용)
     * @return 실행 결과 문자열 또는 "ERROR: " 접두사 오류 메시지
     *
     * 실행 전 환경을 초기화하여 상태를 격리하며, 비결정적 판단은 거부합니다.
     */
    std::string evaluateWorkflow(const std::string& markdown, const std::string& schemaJson) {
        return runWorkflowWithEngine(markdown, schemaJson, false);
    }

    /**
     * @brief 한국어 마크다운 워크플로우를 컴파일하고 바이트코드 VM으로 결정적 실행
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열 (비어 있으면 내장 최소 스키마 사용)
     * @return 실행 결과 문자열 또는 "ERROR: " 접두사 오류 메시지
     *
     * 비결정적 판단은 거부하며, 오류 시 마크다운 줄 번호로 재매핑합니다.
     */
    std::string evaluateWorkflowVm(const std::string& markdown, const std::string& schemaJson) {
        return runWorkflowWithEngine(markdown, schemaJson, true);
    }

    /**
     * @brief 한국어 마크다운 워크플로우의 안전한 오타를 자동 교정하여 JSON 반환
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열 (비어 있으면 내장 최소 스키마 사용)
     * @return 교정된 문서, 적용 횟수, 알림, 경고를 담은 JSON 문자열
     */
    std::string fixWorkflow(const std::string& markdown, const std::string& schemaJson) {
        try {
            korean_ir::DomainSchema schema = loadSchemaFromString(schemaJson);
            const auto fixRes = korean_ir::TypoCorrector::fixDocument(markdown, schema);

            nlohmann::json result{
                {"fixed_document", fixRes.fixedDocument},
                {"applied_fixes", fixRes.appliedFixes},
                {"notices", fixRes.notices},
                {"warnings", fixRes.warnings}
            };
            return result.dump();
        } catch (const std::exception& e) {
            nlohmann::json errJson{
                {"error", std::string("스키마/오타 교정 오류: ") + e.what()},
                {"fixed_document", markdown},
                {"applied_fixes", 0},
                {"notices", nlohmann::json::array()},
                {"warnings", nlohmann::json::array()}
            };
            return errJson.dump();
        }
    }

    /**
     * @brief 환경 초기화 (변수 모두 삭제 및 샌드박스 보안 정책 재적용)
     *
     * 새로운 환경을 생성하고 내장 함수와 브라우저 샌드박스 정책을 다시 설정합니다.
     */
    void reset() {
        env_ = std::make_shared<evaluator::Environment>();
        evaluator::Builtin::registerAllBuiltins();
        applyBrowserSandboxPolicy();
    }

    /**
     * @brief 버전 정보 반환
     * @return KingSejong 버전 문자열
     */
    std::string version() const {
        // 버전은 CMakeLists.txt 의 project(VERSION) 한 곳에서 온다 (KINGSEJONG_VERSION 컴파일 정의)
        return std::string("KingSejong v") + KINGSEJONG_VERSION + " (WebAssembly)";
    }

private:
    /**
     * @struct StreamCapture
     * @brief 실행 중 표준 출력과 표준 오류 스트림을 가로채고 소멸 시 복원하는 RAII 가드
     */
    struct StreamCapture {
        std::ostringstream captured;
        std::streambuf* prevOut;
        std::streambuf* prevErr;

        /**
         * @brief 생성자: std::cout과 std::cerr을 내부 버퍼로 리다이렉트
         */
        StreamCapture()
            : prevOut(std::cout.rdbuf(captured.rdbuf()))
            , prevErr(std::cerr.rdbuf(captured.rdbuf()))
        {}

        /**
         * @brief 소멸자: 원래 스트림 버퍼를 무조건 복원
         */
        ~StreamCapture() {
            std::cout.rdbuf(prevOut);
            std::cerr.rdbuf(prevErr);
        }

        StreamCapture(const StreamCapture&) = delete;
        StreamCapture& operator=(const StreamCapture&) = delete;

        /**
         * @brief 가로챈 출력이 있으면 그대로 반환하고, 없을 때만 마지막 식의 값(null 제외)을 반환
         * @param value 실행 결과 값
         * @return 포맷된 출력 문자열
         *
         * 명시적 `출력()`/`오류_출력()` 결과가 있는 스크립트에서는 반복문·대입문의 잔여 반환값이
         * AST 평가기와 바이트코드 VM 간 출력을 어긋나게 하지 않도록 출력 버퍼만 반환합니다.
         */
        std::string formatResult(const evaluator::Value& value) const {
            std::string text = captured.str();
            if (!text.empty()) {
                if (text.back() == '\n') {
                    text.pop_back();
                }
                return text;
            }
            if (!value.isNull()) {
                return value.toString();
            }
            return text;
        }
    };

    /**
     * @brief 브라우저 WASM용 다층 샌드박스 보안 정책 및 실행 한도 적용
     *
     * 파일시스템/환경변수 쓰기와 HTTP 네트워크 접근을 차단하고 기본 실행 한도를 복원합니다.
     */
    static void applyBrowserSandboxPolicy() {
        security::SecurityManager::reset();
        security::SecurityManager::setMode(security::SecurityMode::SANDBOX);
        security::NetworkSecurityManager::reset();
        security::NetworkSecurityManager::setRateLimit(-1);
        common::ExecutionLimits::current() = common::ExecutionLimits{};
    }

    /**
     * @brief 소스를 렉싱·파싱하고 오류 시 포맷된 에러 메시지를 반환
     * @param code KingSejong 소스 코드
     * @param[out] errorOut 실패 시 "ERROR: " 접두사 오류 메시지
     * @return 파싱된 Program 포인터 (실패 시 nullptr)
     */
    static std::unique_ptr<ast::Program> parseProgramOrError(const std::string& code, std::string& errorOut) {
        lexer::Lexer lexer(code);
        parser::Parser parser(lexer);
        auto program = parser.parseProgram();

        const auto& errors = parser.errors();
        if (!errors.empty()) {
            std::ostringstream oss;
            oss << "파싱 오류:\n";
            for (const auto& error : errors) {
                oss << error << "\n";
            }
            errorOut = "ERROR: " + oss.str();
            return nullptr;
        }

        if (!program) {
            errorOut = "ERROR: 프로그램을 파싱할 수 없습니다.";
            return nullptr;
        }

        return program;
    }

    /**
     * @brief 워크플로우를 컴파일한 뒤 지정된 엔진(AST 평가기 또는 VM)으로 격리 실행
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열
     * @param useVm true이면 바이트코드 VM, false이면 AST 평가기 사용
     * @return 실행 결과 문자열 또는 재매핑된 오류 메시지
     */
    std::string runWorkflowWithEngine(const std::string& markdown, const std::string& schemaJson, bool useVm) {
        try {
            korean_ir::DomainSchema schema = loadSchemaFromString(schemaJson);
            korean_ir::KoreanIRCompiler compiler(std::move(schema));
            const korean_ir::CompileResult res = compiler.compileDocument(markdown);

            if (res.outcome == korean_ir::CompileOutcome::AMBIGUITY_ERROR ||
                res.outcome == korean_ir::CompileOutcome::UNKNOWN_VERB_ERROR ||
                res.outcome == korean_ir::CompileOutcome::COMPILE_ERROR) {
                std::ostringstream oss;
                oss << "ERROR: [" << korean_ir::outcomeToString(res.outcome) << "]";
                if (!res.diagnostics.empty()) {
                    for (const auto& d : res.diagnostics) {
                        oss << "\n줄 " << d.mdLine << ": " << d.message;
                    }
                } else {
                    for (const auto& err : res.errors) {
                        oss << "\n" << err;
                    }
                }
                return oss.str();
            }

            if (res.outcome == korean_ir::CompileOutcome::QUALITATIVE_EFFECT) {
                return "ERROR: 비결정적 판단(판단한다)은 브라우저 결정적 실행 모드에서 허용되지 않습니다.";
            }

            if (res.outcome == korean_ir::CompileOutcome::IGNORED_PROSE) {
                return "";
            }

            std::string output;
            if (useVm) {
                output = evaluateVm(res.ksjCode);
            } else {
                reset();
                output = evaluate(res.ksjCode);
            }

            if (output.rfind("ERROR: ", 0) == 0) {
                return res.sourceMap.remapDiagnostic(output, "");
            }
            return output;
        } catch (const std::exception& e) {
            return std::string("ERROR: ") + e.what();
        }
    }

    /**
     * @brief JSON 문자열에서 도메인 스키마를 로드하거나 내장 최소 스키마를 반환
     * @param schemaJson 도메인 스키마 JSON 문자열
     * @return 로드된 DomainSchema 인스턴스
     */
    static korean_ir::DomainSchema loadSchemaFromString(const std::string& schemaJson) {
        if (schemaJson.find_first_not_of(" \t\r\n") == std::string::npos) {
            return korean_ir::DomainSchema::loadMinimalEmbedded();
        }
        return korean_ir::DomainSchema::loadFromJson(nlohmann::json::parse(schemaJson));
    }

    std::shared_ptr<evaluator::Environment> env_;
};

// Emscripten 바인딩
EMSCRIPTEN_BINDINGS(kingsejong) {
    class_<KingSejongInterpreter>("KingSejongInterpreter")
        .constructor<>()
        .function("evaluate", &KingSejongInterpreter::evaluate)
        .function("evaluateVm", &KingSejongInterpreter::evaluateVm)
        .function("compileWorkflow", &KingSejongInterpreter::compileWorkflow)
        .function("evaluateWorkflow", &KingSejongInterpreter::evaluateWorkflow)
        .function("evaluateWorkflowVm", &KingSejongInterpreter::evaluateWorkflowVm)
        .function("fixWorkflow", &KingSejongInterpreter::fixWorkflow)
        .function("reset", &KingSejongInterpreter::reset)
        .function("version", &KingSejongInterpreter::version)
        ;
}
