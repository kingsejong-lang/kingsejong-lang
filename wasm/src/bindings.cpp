/**
 * @file bindings.cpp
 * @brief KingSejong 언어 WebAssembly JavaScript 바인딩
 * @author KingSejong Team
 * @date 2025-11-14
 *
 * Emscripten embind를 사용하여 JavaScript에서 호출 가능한 API를 제공합니다.
 */

#include <emscripten/bind.h>
#include <string>
#include <sstream>
#include <iostream>

#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "evaluator/Evaluator.h"
#include "runtime/Environment.h"
#include "evaluator/Builtin.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/KoreanIRCompiler.h"
#include <nlohmann/json.hpp>

using namespace emscripten;
using namespace kingsejong;

/**
 * @class KingSejongInterpreter
 * @brief WebAssembly용 KingSejong 인터프리터 래퍼
 *
 * JavaScript에서 사용하기 쉽도록 인터프리터 기능을 캡슐화합니다.
 */
class KingSejongInterpreter {
public:
    /**
     * @brief 인터프리터 생성자
     *
     * 전역 환경을 초기화하고 내장 함수를 등록합니다.
     */
    KingSejongInterpreter()
        : env_(std::make_shared<evaluator::Environment>())
    {
        // 내장 함수 등록
        evaluator::Builtin::registerAllBuiltins();
    }

    /**
     * @brief 코드를 평가하고 결과를 반환
     * @param code KingSejong 소스 코드
     * @return 실행 결과 또는 에러 메시지
     *
     * 코드를 파싱하고 평가한 후 결과를 문자열로 반환합니다.
     * 에러 발생 시 "ERROR: " 접두사와 함께 에러 메시지를 반환합니다.
     */
    std::string evaluate(const std::string& code) {
        try {
            // 렉싱
            lexer::Lexer lexer(code);

            // 파싱
            parser::Parser parser(lexer);
            auto program = parser.parseProgram();

            // 파서 에러 체크
            const auto& errors = parser.errors();
            if (!errors.empty()) {
                std::ostringstream oss;
                oss << "파싱 오류:\n";
                for (const auto& error : errors) {
                    oss << error << "\n";
                }
                return "ERROR: " + oss.str();
            }

            if (!program) {
                return "ERROR: 프로그램을 파싱할 수 없습니다.";
            }

            // 평가. 출력() 은 std::cout 에, 오류_출력() 은 std::cerr 에 쓰므로, 브라우저에 보여 주려면 실행 중
            // 둘 다 가로챈다. (emscripten 기본값은 이것을 console 로 보내 페이지에는 나타나지 않는다.)
            std::ostringstream captured;
            std::streambuf* previous = std::cout.rdbuf(captured.rdbuf());
            std::streambuf* previousErr = std::cerr.rdbuf(captured.rdbuf());
            evaluator::Value result;
            try {
                evaluator::Evaluator evaluator(env_);
                result = evaluator.eval(program.get());
            } catch (...) {
                std::cout.rdbuf(previous);
                std::cerr.rdbuf(previousErr);
                throw;
            }
            std::cout.rdbuf(previous);
            std::cerr.rdbuf(previousErr);

            // 출력된 내용 뒤에 마지막 식의 값(없음 제외)을 붙여 돌려준다
            std::string text = captured.str();
            if (!result.isNull()) {
                text += result.toString();
            } else if (!text.empty() && text.back() == '\n') {
                text.pop_back();
            }
            return text;

        } catch (const std::exception& e) {
            return std::string("ERROR: ") + e.what();
        }
    }

    /**
     * @brief 한국어 마크다운 워크플로우를 컴파일하여 결과 JSON 문자열을 반환
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열 (비어 있으면 내장 최소 스키마 사용)
     * @return outcome, ksj_code, errors, warnings, source_map 필드를 담은 JSON 문자열
     *
     * 파일시스템 없이 인메모리 스키마만으로 워크플로우를 컴파일합니다.
     */
    std::string compileWorkflow(const std::string& markdown, const std::string& schemaJson) {
        try {
            korean_ir::DomainSchema schema = loadSchemaFromString(schemaJson);
            korean_ir::KoreanIRCompiler compiler(std::move(schema));
            const korean_ir::CompileResult res = compiler.compileDocument(markdown);

            nlohmann::json result{
                {"outcome", korean_ir::outcomeToString(res.outcome)},
                {"ksj_code", res.ksjCode},
                {"errors", res.errors},
                {"warnings", res.warnings},
                {"source_map", res.sourceMap.toJson()}
            };
            return result.dump();
        } catch (const std::exception& e) {
            nlohmann::json errJson{
                {"outcome", "COMPILE_ERROR"},
                {"ksj_code", ""},
                {"errors", nlohmann::json::array({std::string("스키마/컴파일 오류: ") + e.what()})},
                {"warnings", nlohmann::json::array()},
                {"source_map", nlohmann::json{{"version", "1.0"}, {"mappings", nlohmann::json::array()}}}
            };
            return errJson.dump();
        }
    }

    /**
     * @brief 한국어 마크다운 워크플로우를 컴파일하고 브라우저 결정적 모드로 실행
     * @param markdown 한국어 마크다운 워크플로우 문서
     * @param schemaJson 도메인 스키마 JSON 문자열 (비어 있으면 내장 최소 스키마 사용)
     * @return 실행 결과 문자열 또는 "ERROR: " 접두사 오류 메시지
     *
     * Layer 3 비결정적 판단(`판단한다`)은 브라우저 결정적 실행 모드에서 거부합니다.
     */
    std::string evaluateWorkflow(const std::string& markdown, const std::string& schemaJson) {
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

            std::string output = evaluate(res.ksjCode);
            if (output.rfind("ERROR: ", 0) == 0) {
                return res.sourceMap.remapDiagnostic(output, "");
            }
            return output;
        } catch (const std::exception& e) {
            return std::string("ERROR: ") + e.what();
        }
    }

    /**
     * @brief 환경 초기화 (변수 모두 삭제)
     *
     * 새로운 환경을 생성하고 내장 함수를 다시 등록합니다.
     */
    void reset() {
        env_ = std::make_shared<evaluator::Environment>();
        evaluator::Builtin::registerAllBuiltins();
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
        .function("compileWorkflow", &KingSejongInterpreter::compileWorkflow)
        .function("evaluateWorkflow", &KingSejongInterpreter::evaluateWorkflow)
        .function("reset", &KingSejongInterpreter::reset)
        .function("version", &KingSejongInterpreter::version)
        ;
}
