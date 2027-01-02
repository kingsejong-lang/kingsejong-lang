cmake_minimum_required(VERSION 3.20)
project(KingSejong VERSION 0.9.2 LANGUAGES CXX)

# C++23 표준 사용
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 컴파일러 경고 설정
if(MSVC)
    # MSVC 는 경고를 에러로 올리지 않는다. 기존 코드에 MSVC 전용 경고(C4244 등)가 남아 있어
    # /WX 를 켜면 Windows 빌드가 한 번도 통과하지 못했다. 경고를 없앤 뒤 /WX 를 다시 켠다.
    # 소스는 UTF-8 이고 식별자에 한글이 있다(builtin_파일_읽기 등). /utf-8 이 없으면 MSVC 가 코드 페이지로 읽어 C3872 를 낸다.
    add_compile_options(/W4 /utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

# 빌드 타입 설정
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# 출력 디렉토리 설정
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# 라이브러리 소스 파일
set(LIB_SOURCES
    src/lexer/Token.cpp
    src/lexer/JosaRecognizer.cpp
    src/lexer/Lexer.cpp
    src/ast/Node.cpp
    src/ast/Visitor.cpp
    src/parser/Parser.cpp
    src/parser/ParserStatements.cpp
    src/parser/ParserLoops.cpp
    src/parser/ParserExpressions.cpp
    src/parser/ParserJosa.cpp
    src/parser/ParserFunctions.cpp
    src/parser/ParserPatterns.cpp
    src/parser/ParserClasses.cpp
    src/semantic/SemanticAnalyzer.cpp
    src/types/Type.cpp
    src/runtime/Value.cpp
    src/runtime/ContainerText.cpp
    src/runtime/ContainerStorage.cpp
    src/runtime/Environment.cpp
    src/evaluator/Evaluator.cpp
    src/evaluator/EvaluatorCalls.cpp
    src/evaluator/EvaluatorClasses.cpp
    src/evaluator/EvaluatorStatements.cpp
    src/evaluator/EvaluatorOperators.cpp
    src/evaluator/EvaluatorArrayMethods.cpp
    src/evaluator/EvaluatorPatterns.cpp
    src/evaluator/Builtin.cpp
    src/evaluator/builtins/BuiltinSupport.cpp
    src/evaluator/builtins/IoBuiltins.cpp
    src/evaluator/builtins/CoreBuiltins.cpp
    src/evaluator/builtins/DictBuiltins.cpp
    src/evaluator/builtins/StringBuiltins.cpp
    src/evaluator/builtins/NumberBuiltins.cpp
    src/evaluator/builtins/FileBuiltins.cpp
    src/evaluator/builtins/JsonBuiltins.cpp
    src/evaluator/builtins/TimeBuiltins.cpp
    src/evaluator/builtins/RegexBuiltins.cpp
    src/evaluator/builtins/CryptoBuiltins.cpp
    src/evaluator/builtins/HttpBuiltins.cpp
    src/evaluator/builtins/DbBuiltins.cpp
    src/evaluator/builtins/AssertBuiltins.cpp
    src/evaluator/builtins/SystemBuiltins.cpp
    src/runtime/EventLoop.cpp
    src/module/ModuleLoader.cpp
    src/repl/Repl.cpp
    src/memory/GC.cpp
    src/bytecode/OpCode.cpp
    src/bytecode/Chunk.cpp
    src/bytecode/Compiler.cpp
    src/bytecode/VM.cpp
    src/jit/HotPathDetector.cpp
    src/security/SecurityManager.cpp
    src/security/NetworkSecurityManager.cpp
    src/error/ErrorReporter.cpp
    src/debugger/BreakpointManager.cpp
    src/debugger/CallStack.cpp
    src/debugger/WatchpointManager.cpp
    src/debugger/CommandParser.cpp
    src/debugger/SourceCodeViewer.cpp
    src/debugger/Debugger.cpp
    src/lsp/JsonRpc.cpp
    src/lsp/DocumentManager.cpp
    src/lsp/LanguageServer.cpp
    src/lsp/CompletionProvider.cpp
    src/lsp/DiagnosticsProvider.cpp
    src/lsp/SymbolTable.cpp
    src/lsp/SymbolCollector.cpp
    src/lsp/RenameStructure.cpp
    src/lsp/RenamePlanner.cpp
    src/lsp/LspUtils.cpp
    src/linter/Linter.cpp
    src/linter/Rule.cpp
    src/linter/rules/UnusedVariableRule.cpp
    src/linter/rules/DeadCodeRule.cpp
    src/linter/rules/NoSelfComparisonRule.cpp
    src/linter/rules/ConstantConditionRule.cpp
    src/linter/rules/EmptyBlockRule.cpp
    src/linter/rules/NoUnusedParameterRule.cpp
    src/linter/rules/NoShadowingRule.cpp
    src/linter/rules/NoMagicNumberRule.cpp
    src/linter/rules/NamingConventionRule.cpp
    src/linter/rules/FunctionComplexityRule.cpp
    src/linter/rules/UnusedImportRule.cpp
    src/linter/rules/ImportOrderRule.cpp
    src/linter/rules/JosaAgreementRule.cpp
    src/formatter/Formatter.cpp
    src/formatter/CommentWeaver.cpp
    src/profiler/Profiler.cpp
    src/config/ConfigLoader.cpp
    src/morphology/Dictionary.cpp
    src/morphology/MorphologicalAnalyzer.cpp
    src/common/Logger.cpp
    src/common/StackGuard.cpp
    src/korean_ir/Sha256.cpp
    src/korean_ir/DiscourseContext.cpp
    src/korean_ir/DomainSchema.cpp
    src/korean_ir/InflectionNormalizer.cpp
    src/korean_ir/KoreanIRCompiler.cpp
    src/korean_ir/SentenceCompiler.cpp
    src/korean_ir/ClauseCompiler.cpp
    src/korean_ir/ConditionCompiler.cpp
    src/korean_ir/StructuralAmbiguity.cpp
    src/korean_ir/LockEntry.cpp
    src/korean_ir/ConstraintGuard.cpp
    src/korean_ir/TextUtil.cpp
    src/korean_ir/SourceMap.cpp
    src/korean_ir/Disambiguator.cpp
    src/korean_ir/TypoCorrector.cpp
    src/korean_ir/QualitativeRuntime.cpp
)

# 라이브러리 생성 (kingsejong_lib)
add_library(kingsejong_lib STATIC ${LIB_SOURCES})
target_include_directories(kingsejong_lib PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(kingsejong_lib PUBLIC nlohmann_json::nlohmann_json)
# SecurityManager 가 파일 이름을 비교할 때 macOS 의 대소문자·유니코드 정규화 함수를 쓴다
if(APPLE)
    target_link_libraries(kingsejong_lib PUBLIC "-framework CoreFoundation")
endif()
# 버전은 project() 한 곳에서만 정한다. --version, REPL 배너, LSP serverInfo 가 모두 이 값을 쓴다.
target_compile_definitions(kingsejong_lib PUBLIC KINGSEJONG_VERSION="${PROJECT_VERSION}")

# SQLite 는 선택이다. 없으면 DB_* 내장 함수가 등록되지 않는다 (Windows 러너처럼 헤더가 없는 환경).
find_package(SQLite3)
if(SQLite3_FOUND)
    target_link_libraries(kingsejong_lib PUBLIC SQLite::SQLite3)
    target_compile_definitions(kingsejong_lib PUBLIC KINGSEJONG_HAS_SQLITE=1)
    message(STATUS "SQLite3: ${SQLite3_VERSION}")
else()
    message(STATUS "SQLite3 not found: DB_* builtins disabled")
endif()

# 명령줄 코드 라이브러리. 실행 파일과 테스트만 링크한다.
# LIB_SOURCES 에 넣으면 WASM 빌드에 명령줄 코드가 들어가므로 따로 둔다.
add_library(kingsejong_cli STATIC
    src/cli/CliOptions.cpp
    src/cli/DebugCommand.cpp
    src/cli/FileIO.cpp
    src/cli/FormatCommand.cpp
    src/cli/LintCommand.cpp
    src/cli/LspCommand.cpp
    src/cli/SchemaPath.cpp
    src/cli/SourceRunner.cpp
    src/cli/WorkflowCommand.cpp
    src/cli/WorkflowLock.cpp
    src/cli/WorkflowPolicy.cpp
    src/cli/WorkflowQualitative.cpp
)
target_link_libraries(kingsejong_cli PUBLIC kingsejong_lib)

# 실행 파일 소스
set(SOURCES
    src/main.cpp
)

# 실행 파일 생성
add_executable(kingsejong ${SOURCES})

# 인클루드 디렉토리 설정
target_include_directories(kingsejong PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)

# 라이브러리 링크
target_link_libraries(kingsejong PRIVATE kingsejong_cli)

# 플랫폼별 설정
if(WIN32)
    # Windows 특정 설정
    target_compile_definitions(kingsejong PRIVATE UNICODE _UNICODE)
elseif(APPLE)
    # macOS 특정 설정
    target_compile_options(kingsejong PRIVATE -stdlib=libc++)
elseif(UNIX)
    # Linux 특정 설정
    target_link_libraries(kingsejong PRIVATE pthread)
endif()

# 테스트 활성화
enable_testing()

# GoogleTest 설정
include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.14.0
)
# Windows에서 gtest 빌드 설정
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# 가져온 서드파티 헤더는 시스템 헤더로 취급한다. 우리 코드는 -Werror 로 빌드하지만
# googletest 1.14 헤더가 Apple clang 21 의 -Wcharacter-conversion 에 걸려 빌드가 깨진다.
foreach(_dep gtest gmock gtest_main gmock_main)
    if(TARGET ${_dep})
        get_target_property(_inc ${_dep} INTERFACE_INCLUDE_DIRECTORIES)
        if(_inc)
            set_target_properties(${_dep} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_inc}")
        endif()
        # googletest 자체를 컴파일할 때도 위의 -Werror 가 적용된다. 서드파티 코드의 경고로
        # 우리 빌드가 깨지지 않게 한다.
        if(NOT MSVC)
            target_compile_options(${_dep} PRIVATE -Wno-error)
        endif()
    endif()
endforeach()

# nlohmann/json 설정 (LSP용)
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(json)

# 테스트 파일 수집
file(GLOB_RECURSE TEST_SOURCES "tests/*.cpp")

if(TEST_SOURCES)
    # 테스트 실행 파일 생성
    add_executable(kingsejong_tests ${TEST_SOURCES})

    # 테스트에 필요한 라이브러리 링크
    target_link_libraries(kingsejong_tests
        PRIVATE
        kingsejong_cli
        GTest::gtest_main
        GTest::gmock_main
    )

    # 테스트 인클루드 디렉토리
    target_include_directories(kingsejong_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/tests
    )

    # CTest에 테스트 추가
    include(GoogleTest)
    # 테스트 목록 탐색은 테스트 실행 파일을 한 번 띄운다. Windows Debug 빌드는 뜨는 데
    # 기본 제한(5초)을 넘기기도 하므로 넉넉히 둔다.
    gtest_discover_tests(kingsejong_tests
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        DISCOVERY_TIMEOUT 120
    )

    # 포매터의 주석 자리 시험을 더 많은 토큰 경계에서 돌린다. 오래 걸려서 테스트 실행 파일을 그냥 돌릴 때는
    # 일부만 본다. 필터에 맞는 시험이 없으면 googletest 는 성공으로 끝나므로 그 경우를 실패로 바꾼다.
    add_test(
        NAME fmt-comment-boundaries
        COMMAND kingsejong_tests --gtest_filter=CommentPlacementTest.TokenBoundariesOfExamplesAndStdlib
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    set_tests_properties(fmt-comment-boundaries PROPERTIES
        ENVIRONMENT "KSJ_FMT_ALL_BOUNDARIES=1"
        FAIL_REGULAR_EXPRESSION "Running 0 tests")
endif()

# examples/*.ksj 를 실제 바이너리로 실행해 examples/expected/*.out 과 비교한다.
# 문서의 예제가 거짓이 되는 순간 빌드가 깨지게 하는 종단 테스트다.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    # SQLite 가 없는 빌드(Windows 러너)에는 DB_* 내장 함수가 없어 stdlib_db 예제를 돌릴 수 없다.
    set(EXAMPLES_EXCLUDE_ARGS)
    if(NOT SQLite3_FOUND)
        set(EXAMPLES_EXCLUDE_ARGS --exclude stdlib_db.ksj)
    endif()
    add_test(
        NAME examples
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/examples/run_examples.py
                --interpreter $<TARGET_FILE:kingsejong> ${EXAMPLES_EXCLUDE_ARGS}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # 같은 예제를 --vm 으로도 돌린다. 평가기와 달라야 정상인 예제는 KNOWN_FAILURES_VM 에 적는다.
    add_test(
        NAME examples-vm
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/examples/run_examples.py
                --interpreter $<TARGET_FILE:kingsejong> --interpreter-flag=--vm
                --known-failures ${CMAKE_SOURCE_DIR}/examples/expected/KNOWN_FAILURES_VM
                ${EXAMPLES_EXCLUDE_ARGS}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # 두 실행은 같은 작업 디렉터리에 예제가 만드는 파일(stdlib_io·json·os)을 공유하므로 동시에 돌리지 않는다.
    set_tests_properties(examples examples-vm PROPERTIES RESOURCE_LOCK examples-workdir)
    # 작은 프로그램을 평가기와 --vm 으로 돌려 표준 출력, 표준 오류, 종료 코드를 통째로 비교한다.
    # 지금 다른 프로그램에는 <이름>.known 이 있고, 차이를 고치면 그 파일을 지워야 통과한다.
    add_test(
        NAME parity
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/parity/run_parity.py
                --interpreter $<TARGET_FILE:kingsejong> --programs ${CMAKE_SOURCE_DIR}/tests/parity/programs -v
    )
    # 비교 실행기의 판정을 가짜 실행기로 확인한다. -B 는 소스 폴더에 __pycache__ 를 남기지 않게 한다
    add_test(
        NAME parity-selftest
        COMMAND ${Python3_EXECUTABLE} -B -m unittest test_run_parity
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests/parity
    )
    add_test(
        NAME korean-ir-phase1
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/korean_ir/verify_phase1.py
                --interpreter $<TARGET_FILE:kingsejong>
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME korean-ir-phase2
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/korean_ir/verify_phase2.py
                --interpreter $<TARGET_FILE:kingsejong> --gate ALL
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME korean-ir-phase3
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/korean_ir/verify_phase3.py
                --interpreter $<TARGET_FILE:kingsejong> --gate ALL
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME korean-ir-phase4
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/korean_ir/verify_phase4.py
                --interpreter $<TARGET_FILE:kingsejong> --gate ALL
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # 하향·실행 결과가 골든 파일과 같은지 본다. 결과를 바꿨으면 --update 로 갱신해 차이를 함께 커밋한다.
    add_test(
        NAME korean-ir-golden
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/korean_ir/verify_golden.py
                --interpreter $<TARGET_FILE:kingsejong>
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # stdlib 모듈마다 있는 시험(tests/stdlib/modules)을 평가기와 VM 으로 돌리고, 시험이 부르지 않는 함수를 찾는다
    set(STDLIB_MODULES_SKIP_ARGS)
    if(NOT SQLite3_FOUND)
        set(STDLIB_MODULES_SKIP_ARGS --skip db)
    endif()
    add_test(
        NAME stdlib-modules
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/stdlib/run_module_tests.py
                --binary $<TARGET_FILE:kingsejong> ${STDLIB_MODULES_SKIP_ARGS}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # 성능 비교 도구(benchmarks/regression_test.py)를 가짜 실행 파일로 검사한다. CPU 시간을 재므로
    # 다른 테스트와 함께 돌리지 않는다. Windows 에는 도구가 쓰는 os.wait4 가 없다.
    if(NOT WIN32)
        add_test(
            NAME perf-gate
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/cli/perf_gate_test.py
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
        set_tests_properties(perf-gate PROPERTIES RUN_SERIAL TRUE)
    endif()
    # 외부 의존성을 더하거나 버전을 올리면서 THIRD_PARTY_NOTICES.md 를 고치지 않으면 실패한다
    add_test(
        NAME third-party-notices
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_third_party.py
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME third-party-scripts
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/cli/third_party_test.py
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    # CLI·LSP·디버거·REPL 실행 파일의 프로세스 경계 종단 테스트.
    foreach(_suite cli lsp debugger repl)
        add_test(
            NAME tooling-${_suite}
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/tooling/test_${_suite}.py
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
        set_tests_properties(tooling-${_suite} PROPERTIES
            ENVIRONMENT "KINGSEJONG=$<TARGET_FILE:kingsejong>;PYTHONIOENCODING=utf-8;PYTHONDONTWRITEBYTECODE=1"
            TIMEOUT 120
        )
    endforeach()
    add_test(
        NAME cli-process-exit
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/cli/process_exit.py
                $<TARGET_FILE:kingsejong>
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME builtin-test-coverage
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/cli/builtin_test_coverage.py
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
endif()

# 스크립트 이름 뒤의 인자와 -- 뒤의 인자가 명령줄_인자() 로 넘어가는지 실제 바이너리로 본다
add_test(
    NAME cli-arguments
    COMMAND $<TARGET_FILE:kingsejong> tests/cli/print_args.ksj a "b c" -- -n --vm
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
set_tests_properties(cli-arguments PROPERTIES
    PASS_REGULAR_EXPRESSION "^\\[tests/cli/print_args\\.ksj, a, b c, -n, --vm\\]")

# 파일 실행은 실행 한도가 없고, --sandbox 는 기본 한도에서 멈춘다.
# 느린 빌드(디버그·sanitizer)에서는 평가 1000만 번보다 5초 한도에 먼저 걸리므로 둘 다 받는다
add_test(
    NAME cli-limits-file
    COMMAND $<TARGET_FILE:kingsejong> tests/cli/long_loop.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
set_tests_properties(cli-limits-file PROPERTIES PASS_REGULAR_EXPRESSION "^끝 2000000")
add_test(
    NAME cli-limits-sandbox
    COMMAND $<TARGET_FILE:kingsejong> --sandbox tests/cli/long_loop.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
set_tests_properties(cli-limits-sandbox PROPERTIES PASS_REGULAR_EXPRESSION "최대 (평가 횟수|실행 시간) 초과")

# 모든 stdlib 모듈을 함께 가져와도 이름 충돌이 없다
add_test(
    NAME stdlib-import-all
    COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/import_all_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME stdlib-import-all-vm
    COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/import_all_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
set_tests_properties(stdlib-import-all stdlib-import-all-vm PROPERTIES PASS_REGULAR_EXPRESSION "^ok")

# fmt --check 는 파일을 고치지 않고 포맷이 필요한지만 종료 코드로 알린다
add_test(
    NAME cli-fmt-check
    COMMAND ${CMAKE_COMMAND}
        -DKINGSEJONG=$<TARGET_FILE:kingsejong>
        -DSOURCE=${CMAKE_SOURCE_DIR}/tests/cli/fmt_unformatted.ksj
        -DWORK=${CMAKE_BINARY_DIR}/fmt-check
        -P ${CMAKE_SOURCE_DIR}/tests/cli/fmt_check.cmake
)

# KingSejong 코드로 쓴 stdlib 모듈(char, bytes, convert, text, search)을 평가기와 VM 으로 검사한다 (assert_* 가 실패하면 종료 코드 1)
add_test(
    NAME stdlib-char-bytes
    COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/char_bytes_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME stdlib-char-bytes-vm
    COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/char_bytes_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME stdlib-libc-core
    COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/libc_core_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME stdlib-libc-core-vm
    COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/libc_core_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME stdlib-libc-rest
    COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/libc_rest_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME stdlib-libc-rest-vm
    COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/libc_rest_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
# SQLite 가 없는 빌드에는 DB_* 내장 함수가 없어 stdlib/db 를 돌릴 수 없다
if(SQLite3_FOUND)
    add_test(
        NAME stdlib-db
        COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/db_test.ksj
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME stdlib-db-vm
        COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/db_test.ksj
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
endif()

# 딕셔너리·assert·HTTP 내장 함수 계약 시험 (외부 서버 없이 실행)
add_test(
    NAME builtin-contract
    COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/builtin_contract_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
add_test(
    NAME builtin-contract-vm
    COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/builtin_contract_test.ksj
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)
set_tests_properties(builtin-contract builtin-contract-vm PROPERTIES PASS_REGULAR_EXPRESSION "^ok")

# SQLite 가 있는 빌드에서만 메모리 DB 수명 주기 시험을 등록한다
if(SQLite3_FOUND)
    add_test(
        NAME db-lifecycle
        COMMAND $<TARGET_FILE:kingsejong> tests/stdlib/db_lifecycle_test.ksj
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    add_test(
        NAME db-lifecycle-vm
        COMMAND $<TARGET_FILE:kingsejong> --vm tests/stdlib/db_lifecycle_test.ksj
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
    set_tests_properties(db-lifecycle db-lifecycle-vm PROPERTIES PASS_REGULAR_EXPRESSION "^ok")
endif()

# 설치 규칙
# 설치된 바이너리가 stdlib 를 찾을 수 있게 위치를 컴파일 시점에 알려 준다
target_compile_definitions(kingsejong_lib PUBLIC KINGSEJONG_STDLIB_DIR="${CMAKE_INSTALL_PREFIX}/share/kingsejong")
install(DIRECTORY stdlib DESTINATION share/kingsejong)

install(TARGETS kingsejong
    RUNTIME DESTINATION bin
)

# ============================================================================
# WebAssembly 빌드 (Emscripten)
# ============================================================================
if(EMSCRIPTEN)
    message(STATUS "Building for WebAssembly with Emscripten")

    # WASM 용 라이브러리 소스: 네이티브 라이브러리와 같은 목록에서 브라우저에 없는 것만 뺀다.
    # lsp·debugger·repl(stdin/소켓 기반 도구), linter·formatter·profiler·config(CLI 전용).
    set(WASM_LIB_SOURCES ${LIB_SOURCES})
    list(FILTER WASM_LIB_SOURCES EXCLUDE REGEX "src/(jit|lsp|debugger|repl|linter|formatter|profiler|config)/")
    # 핫 패스 감지기는 평가기가 부르는 카운터라 남긴다.
    list(APPEND WASM_LIB_SOURCES src/jit/HotPathDetector.cpp)

    # WASM 라이브러리 생성
    add_library(kingsejong_wasm_lib STATIC ${WASM_LIB_SOURCES})
    target_include_directories(kingsejong_wasm_lib PUBLIC
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/include
    )
    target_link_libraries(kingsejong_wasm_lib PUBLIC nlohmann_json::nlohmann_json)
    target_compile_definitions(kingsejong_wasm_lib PUBLIC KINGSEJONG_WASM=1 KINGSEJONG_VERSION="${PROJECT_VERSION}")
    # KingSejong 평가기(반환·중단·계속·시도/오류)와 런타임 오류가 C++ 예외를 사용하므로
    # 컴파일과 링크 양쪽 모두에 Emscripten C++ 예외 처리를 활성화해야 한다.
    target_compile_options(kingsejong_wasm_lib PUBLIC -fexceptions)

    # WASM 바인딩 타겟
    add_executable(kingsejong_wasm
        wasm/src/bindings.cpp
    )

    target_include_directories(kingsejong_wasm PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/wasm/include
    )

    target_link_libraries(kingsejong_wasm PRIVATE kingsejong_wasm_lib)
    target_compile_options(kingsejong_wasm PRIVATE -fexceptions)
    target_link_options(kingsejong_wasm PRIVATE -fexceptions)

    # Emscripten 링커 플래그
    set_target_properties(kingsejong_wasm PROPERTIES
        LINK_FLAGS "\
            -s WASM=1 \
            -s MODULARIZE=1 \
            -s EXPORT_NAME='createKingSejong' \
            -s ALLOW_MEMORY_GROWTH=1 \
            -s EXPORTED_RUNTIME_METHODS='[\"ccall\",\"cwrap\"]' \
            -s EXPORTED_FUNCTIONS='[\"_malloc\",\"_free\"]' \
            -s ENVIRONMENT=web \
            -s FILESYSTEM=0 \
            -s ASSERTIONS=1 \
            --bind \
            -O3"
    )

    # 출력 파일 설정
    set_target_properties(kingsejong_wasm PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/wasm
        OUTPUT_NAME "kingsejong"
    )

    message(STATUS "WASM output: ${CMAKE_BINARY_DIR}/wasm/kingsejong.js")
    message(STATUS "WASM module: ${CMAKE_BINARY_DIR}/wasm/kingsejong.wasm")
endif()

# 프로젝트 정보 출력
message(STATUS "KingSejong Language Interpreter")
message(STATUS "Version: ${PROJECT_VERSION}")
message(STATUS "C++ Standard: C++${CMAKE_CXX_STANDARD}")
message(STATUS "Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
