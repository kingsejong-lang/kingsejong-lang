/**
 * @file DbBuiltins.cpp
 * @brief SQLite 데이터베이스 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "security/SecurityManager.h"
#include <memory>
#include <stdexcept>
#include <unordered_map>

// SQLite 데이터베이스
#ifdef KINGSEJONG_HAS_SQLITE
#include <sqlite3.h>
#endif

namespace kingsejong {
namespace evaluator {
namespace builtins {

// ============================================================================
// SQLite 데이터베이스 함수
// ============================================================================

#ifdef KINGSEJONG_HAS_SQLITE
// DB 연결 관리
static std::unordered_map<int64_t, sqlite3*> db_connections;
static int64_t next_db_id = 1;

/**
 * @brief DB_열기(경로) - SQLite 데이터베이스 열기
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return DB 연결 ID (정수)
 */
static Value builtin_DB_열기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_열기(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("DB_열기(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::WRITE)) {
        throw std::runtime_error("데이터베이스 열기 권한이 거부되었습니다: " + path);
    }

    // SQLite 는 file: 로 시작하는 이름을 URI 로 읽고 .. 을 스스로 지워, 검사한 것과 다른 파일을 열 수 있다.
    // 제한이 있으면 검사한 경로를 연다. 그 경로에는 .. 도 링크도 없어 SQLite 와 운영체제가 같은 파일로 읽는다
    std::string checkedPath = path;
    if (security::SecurityManager::hasRestrictions() && path != ":memory:") {
        const auto normalized = security::SecurityManager::normalizePath(path);
        if (!normalized) {
            throw std::runtime_error("데이터베이스 열기 권한이 거부되었습니다: " + path);
        }
#if defined(_WIN32)
        // normalizePath 가 스트림을 떼므로, 그대로 넘기면 스트림 대신 본체 파일을 열게 된다
        if (security::SecurityManager::stripWindowsStreams(path) != path) {
            throw std::runtime_error("데이터베이스를 열 수 없습니다: " + path);
        }
#endif
        checkedPath = *normalized;
    }
    sqlite3* db = nullptr;

    int rc = sqlite3_open(checkedPath.c_str(), &db);
    if (rc != SQLITE_OK) {
        std::string error = "데이터베이스를 열 수 없습니다: " + std::string(sqlite3_errmsg(db));
        sqlite3_close(db);
        throw std::runtime_error(error);
    }

    int64_t db_id = next_db_id++;
    db_connections[db_id] = db;

    return Value::createInteger(db_id);
}

/**
 * @brief DB_닫기(연결ID) - 데이터베이스 연결 닫기
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 * @return null
 */
static Value builtin_DB_닫기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_닫기(연결ID): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("DB_닫기(연결ID): 정수 타입이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    sqlite3_close(it->second);
    db_connections.erase(it);

    return Value::createNull();
}

/**
 * @brief SQL 한 문장을 준비해 값을 바인딩하고 실행한다 (DB_실행·DB_쿼리의 세 번째 인자)
 *
 * SQL 안의 `?` 자리에 매개변수 배열의 값을 차례로 넣는다. 값은 SQL 텍스트에 이어 붙이지 않고
 * SQLite 가 값으로만 다루므로, 외부 입력을 넣어도 SQL 로 해석되지 않는다.
 * 정수·실수·문자열·논리(1/0)·없음(NULL)을 받는다.
 *
 * @param results 결과 행을 담을 배열. nullptr 이면 행을 버린다(DB_실행)
 */
static void run_bound_statement(sqlite3* db, const std::string& sql, const std::vector<Value>& params,
                                std::vector<Value>* results, const char* who)
{
    sqlite3_stmt* stmt = nullptr;
    const char* tail = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, &tail) != SQLITE_OK) {
        throw std::runtime_error(std::string(who) + " 오류: " + sqlite3_errmsg(db));
    }
    // 준비한 문장을 어떤 경로로 나가든 해제한다
    std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> guard(stmt, sqlite3_finalize);

    if (tail && std::string(tail).find_first_not_of(" \t\r\n;") != std::string::npos) {
        throw std::runtime_error(std::string(who) + ": 매개변수를 쓸 때는 SQL 문장을 하나만 줄 수 있습니다");
    }
    int expected = sqlite3_bind_parameter_count(stmt);
    if (expected != static_cast<int>(params.size())) {
        throw std::runtime_error(std::string(who) + ": SQL 의 자리표시자는 " + std::to_string(expected) +
                                 "개인데 매개변수는 " + std::to_string(params.size()) + "개입니다");
    }
    for (int i = 0; i < expected; ++i) {
        const Value& v = params[static_cast<size_t>(i)];
        int rc = SQLITE_OK;
        if (v.isInteger()) {
            rc = sqlite3_bind_int64(stmt, i + 1, v.asInteger());
        } else if (v.isFloat()) {
            rc = sqlite3_bind_double(stmt, i + 1, v.asFloat());
        } else if (v.isString()) {
            const std::string& text = v.asString();
            rc = sqlite3_bind_text(stmt, i + 1, text.c_str(), static_cast<int>(text.size()), SQLITE_TRANSIENT);
        } else if (v.isBoolean()) {
            rc = sqlite3_bind_int(stmt, i + 1, v.asBoolean() ? 1 : 0);
        } else if (v.isNull()) {
            rc = sqlite3_bind_null(stmt, i + 1);
        } else {
            throw std::runtime_error(std::string(who) + ": 매개변수는 정수·실수·문자열·논리·없음만 쓸 수 있습니다 (" +
                                     std::to_string(i + 1) + "번째)");
        }
        if (rc != SQLITE_OK) {
            throw std::runtime_error(std::string(who) + " 오류: " + sqlite3_errmsg(db));
        }
    }

    int columns = sqlite3_column_count(stmt);
    int rc = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (!results) {
            continue;
        }
        // DB_쿼리(연결ID, SQL) 과 같은 모양: 첫 행이 있을 때 컬럼 이름 행을 먼저 넣고, 값은 문자열이나 없음
        if (results->empty()) {
            std::vector<Value> names;
            for (int c = 0; c < columns; ++c) {
                names.push_back(Value::createString(sqlite3_column_name(stmt, c)));
            }
            results->push_back(Value::createArray(names));
        }
        std::vector<Value> row;
        for (int c = 0; c < columns; ++c) {
            const unsigned char* text = sqlite3_column_text(stmt, c);
            row.push_back(text ? Value::createString(reinterpret_cast<const char*>(text)) : Value::createNull());
        }
        results->push_back(Value::createArray(row));
    }
    if (rc != SQLITE_DONE) {
        throw std::runtime_error(std::string(who) + " 오류: " + sqlite3_errmsg(db));
    }
}

/**
 * @brief DB_실행(연결ID, SQL) - SQL 실행 (INSERT, UPDATE, DELETE 등)
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 *   - `[1]` SQL 문장 (문자열)
 *   - `[2]` (선택) `?` 자리에 넣을 값 배열. 주면 문장 하나만 실행한다
 * @return null
 */
static Value builtin_DB_실행(const std::vector<Value>& args)
{
    if (args.size() != 2 && args.size() != 3) {
        throw std::runtime_error("DB_실행(연결ID, SQL, [매개변수]): 2개 또는 3개의 인자가 필요합니다");
    }
    if (!args[0].isInteger() || !args[1].isString()) {
        throw std::runtime_error("DB_실행: 첫 번째는 정수, 두 번째는 문자열이어야 합니다");
    }
    if (args.size() == 3 && !args[2].isArray()) {
        throw std::runtime_error("DB_실행: 세 번째 인자(매개변수)는 배열이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    std::string sql = args[1].asString();

    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    if (args.size() == 3) {
        run_bound_statement(it->second, sql, args[2].asArray(), nullptr, "DB_실행");
        return Value::createNull();
    }

    char* error_msg = nullptr;
    int rc = sqlite3_exec(it->second, sql.c_str(), nullptr, nullptr, &error_msg);

    if (rc != SQLITE_OK) {
        std::string error = "SQL 실행 오류: " + std::string(error_msg);
        sqlite3_free(error_msg);
        throw std::runtime_error(error);
    }

    return Value::createNull();
}

/**
 * @brief DB_쿼리(연결ID, SQL) - SQL 쿼리 실행 및 결과 반환
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 *   - `[1]` SQL SELECT 문장 (문자열)
 *   - `[2]` (선택) `?` 자리에 넣을 값 배열
 * @return 결과 배열 [["col1", "col2", ...], [val1, val2, ...], ...]
 */
static int query_callback(void* data, int argc, char** argv, char** col_names)
{
    auto* results = static_cast<std::vector<Value>*>(data);

    // 첫 번째 행이면 컬럼 이름 추가
    if (results->empty()) {
        std::vector<Value> columns;
        for (int i = 0; i < argc; i++) {
            columns.push_back(Value::createString(col_names[i]));
        }
        results->push_back(Value::createArray(columns));
    }

    // 데이터 행 추가
    std::vector<Value> row;
    for (int i = 0; i < argc; i++) {
        if (argv[i]) {
            row.push_back(Value::createString(argv[i]));
        } else {
            row.push_back(Value::createNull());
        }
    }
    results->push_back(Value::createArray(row));

    return 0;
}

static Value builtin_DB_쿼리(const std::vector<Value>& args)
{
    if (args.size() != 2 && args.size() != 3) {
        throw std::runtime_error("DB_쿼리(연결ID, SQL, [매개변수]): 2개 또는 3개의 인자가 필요합니다");
    }
    if (!args[0].isInteger() || !args[1].isString()) {
        throw std::runtime_error("DB_쿼리: 첫 번째는 정수, 두 번째는 문자열이어야 합니다");
    }
    if (args.size() == 3 && !args[2].isArray()) {
        throw std::runtime_error("DB_쿼리: 세 번째 인자(매개변수)는 배열이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    std::string sql = args[1].asString();

    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    std::vector<Value> results;
    if (args.size() == 3) {
        run_bound_statement(it->second, sql, args[2].asArray(), &results, "DB_쿼리");
        return Value::createArray(results);
    }

    char* error_msg = nullptr;
    int rc = sqlite3_exec(it->second, sql.c_str(), query_callback, &results, &error_msg);

    if (rc != SQLITE_OK) {
        std::string error = "SQL 쿼리 오류: " + std::string(error_msg);
        sqlite3_free(error_msg);
        throw std::runtime_error(error);
    }

    return Value::createArray(results);
}

/**
 * @brief DB_마지막_ID(연결ID) - 마지막 INSERT의 ROWID 반환
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 * @return 마지막 삽입 ID (정수)
 */
static Value builtin_DB_마지막_ID(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_마지막_ID(연결ID): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("DB_마지막_ID(연결ID): 정수 타입이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    int64_t last_id = sqlite3_last_insert_rowid(it->second);
    return Value::createInteger(last_id);
}

/**
 * @brief DB_영향받은_행수(연결ID) - 마지막 쿼리로 영향받은 행 수
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 * @return 영향받은 행 수 (정수)
 */
static Value builtin_DB_영향받은_행수(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_영향받은_행수(연결ID): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("DB_영향받은_행수(연결ID): 정수 타입이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    int changes = sqlite3_changes(it->second);
    return Value::createInteger(changes);
}
#endif  // KINGSEJONG_HAS_SQLITE

void registerDbBuiltins()
{
    // ========== SQLite 데이터베이스 ==========
#ifdef KINGSEJONG_HAS_SQLITE
    Builtin::registerBuiltin("DB_열기", builtin_DB_열기);
    Builtin::registerBuiltin("DB_닫기", builtin_DB_닫기);
    Builtin::registerBuiltin("DB_실행", builtin_DB_실행);
    Builtin::registerBuiltin("DB_쿼리", builtin_DB_쿼리);
    Builtin::registerBuiltin("DB_마지막_ID", builtin_DB_마지막_ID);
    Builtin::registerBuiltin("DB_영향받은_행수", builtin_DB_영향받은_행수);
#endif
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
