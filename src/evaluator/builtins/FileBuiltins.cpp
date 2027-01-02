/**
 * @file FileBuiltins.cpp
 * @brief 파일, 디렉토리, 경로 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "security/SecurityManager.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace kingsejong {
namespace evaluator {
namespace builtins {

// ============================================================================
// 파일 I/O 함수
// ============================================================================

/**
 * @brief 파일_읽기(경로) - 파일의 전체 내용을 읽어 문자열로 반환
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return 파일 내용 (문자열) 또는 에러
 */
static Value builtin_파일_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_읽기() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_읽기() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    std::ifstream file(filepath);

    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    file.close();

    return Value::createString(buffer.str());
}

/**
 * @brief 파일_쓰기(경로, 내용) - 파일에 내용을 씁니다 (덮어쓰기)
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 *   - `[1]` 파일에 쓸 내용 (문자열)
 * @return null
 */
static Value builtin_파일_쓰기(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_쓰기() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_쓰기() 함수의 첫 번째 인자는 문자열(파일 경로)이어야 합니다");
    }

    if (!args[1].isString()) {
        throw std::runtime_error("파일_쓰기() 함수의 두 번째 인자는 문자열(내용)이어야 합니다");
    }

    std::string filepath = args[0].asString();
    std::string content = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    std::ofstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    file << content;
    file.close();

    return Value::createNull();
}

/**
 * @brief 파일_바이트_읽기(경로) - 파일을 바이트 단위로 읽는다
 *
 * 텍스트로 해석하지 않고(줄바꿈 변환 없음) 바이트 하나를 0~255 정수 하나로 돌려준다.
 *
 * @param args 파일 경로 (문자열, 1개)
 * @return 정수 배열. 예: "AB" 가 든 파일 → [65, 66]
 */
static Value builtin_파일_바이트_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1 || !args[0].isString())
    {
        throw std::runtime_error("파일_바이트_읽기() 함수는 파일 경로(문자열) 1개가 필요합니다");
    }
    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    std::ifstream file(filepath, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    std::vector<Value> bytes;
    char c = 0;
    while (file.get(c))
    {
        bytes.push_back(Value::createInteger(static_cast<unsigned char>(c)));
    }
    return Value::createArray(bytes);
}

/**
 * @brief 파일_바이트_쓰기(경로, 바이트들) - 0~255 정수 배열을 바이트로 쓴다 (덮어쓰기)
 *
 * 모든 요소를 먼저 검사하므로, 잘못된 요소가 있으면 파일을 건드리지 않고 오류를 낸다.
 *
 * @param args
 *   - `[0]` 파일 경로 (문자열)
 *   - `[1]` 바이트 배열 (0~255 정수)
 * @return null
 */
static Value builtin_파일_바이트_쓰기(const std::vector<Value>& args)
{
    if (args.size() != 2 || !args[0].isString() || !args[1].isArray())
    {
        throw std::runtime_error("파일_바이트_쓰기() 함수는 파일 경로(문자열)와 바이트 배열이 필요합니다");
    }
    std::string filepath = args[0].asString();
    const auto& values = args[1].asArray();

    std::string data;
    data.reserve(values.size());
    for (size_t i = 0; i < values.size(); ++i)
    {
        const Value& v = values[i];
        if (!v.isInteger() || v.asInteger() < 0 || v.asInteger() > 255)
        {
            throw std::runtime_error(
                "파일_바이트_쓰기() 의 바이트는 0~255 정수여야 합니다: " + std::to_string(i) + "번째 값 " +
                v.toString());
        }
        data.push_back(static_cast<char>(static_cast<unsigned char>(v.asInteger())));
    }

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    std::ofstream file(filepath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!file) {
        throw std::runtime_error("파일에 쓸 수 없습니다: " + filepath);
    }

    return Value::createNull();
}

/**
 * @brief 파일_추가(경로, 내용) - 파일에 내용을 추가합니다 (append)
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 *   - `[1]` 파일에 추가할 내용 (문자열)
 * @return null
 */
static Value builtin_파일_추가(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_추가() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_추가() 함수의 첫 번째 인자는 문자열(파일 경로)이어야 합니다");
    }

    if (!args[1].isString()) {
        throw std::runtime_error("파일_추가() 함수의 두 번째 인자는 문자열(내용)이어야 합니다");
    }

    std::string filepath = args[0].asString();
    std::string content = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    std::ofstream file(filepath, std::ios::app);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    file << content;
    file.close();

    return Value::createNull();
}

/**
 * @brief 파일_존재(경로) - 파일이 존재하는지 확인
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return 존재 여부 (불리언)
 */
static Value builtin_파일_존재(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_존재() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_존재() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    bool exists = std::filesystem::exists(filepath);

    return Value::createBoolean(exists);
}

/**
 * @brief 줄별_읽기(경로) - 파일을 줄별로 읽어 배열로 반환
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return 줄들의 배열
 */
static Value builtin_줄별_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("줄별_읽기() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("줄별_읽기() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }
    std::ifstream file(filepath);

    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    std::vector<Value> lines;
    std::string line;

    while (std::getline(file, line)) {
        lines.push_back(Value::createString(line));
    }

    file.close();

    return Value::createArray(lines);
}

/**
 * @brief 파일_삭제(경로) - 파일을 삭제
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return null
 */
static Value builtin_파일_삭제(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_삭제() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_삭제() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::DELETE)) {
        throw std::runtime_error("파일 삭제 권한이 거부되었습니다: " + filepath);
    }

    if (!std::filesystem::exists(filepath)) {
        throw std::runtime_error("파일이 존재하지 않습니다: " + filepath);
    }

    if (!std::filesystem::remove(filepath)) {
        throw std::runtime_error("파일을 삭제할 수 없습니다: " + filepath);
    }

    return Value::createNull();
}

/**
 * @brief 디렉토리_생성(경로) - 디렉토리를 생성 (중첩 디렉토리 지원)
 *
 * @param args 인자 배열
 *   - `[0]` 디렉토리 경로 (문자열)
 * @return null
 */
static Value builtin_디렉토리_생성(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_생성() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_생성() 함수의 인자는 문자열(디렉토리 경로)이어야 합니다");
    }

    std::string dirpath = args[0].asString();
    // 보안 검사
    const auto checkedPath = security::SecurityManager::normalizePath(dirpath);
    if (!checkedPath || !security::SecurityManager::checkFileAccess(dirpath, security::FileOperation::WRITE)) {
        throw std::runtime_error("디렉토리 생성 권한이 거부되었습니다: " + dirpath);
    }

#if defined(_WIN32)
    // normalizePath 가 스트림을 떼므로, 스트림이 든 경로를 그대로 만들면 본체 이름의 폴더가 생긴다
    if (security::SecurityManager::stripWindowsStreams(dirpath) != dirpath) {
        throw std::runtime_error("디렉토리를 생성할 수 없습니다: " + dirpath + " (스트림 경로에는 디렉토리를 생성할 수 없습니다)");
    }
#endif

    // 받은 경로를 그대로 만들면 a/../b 의 a 처럼 검사하지 않은 폴더도 생기므로 검사한 경로를 만든다
    std::error_code ec;
    if (!std::filesystem::create_directories(*checkedPath, ec) && ec) {
        // create_directories는 이미 존재하면 오류 없이 false 반환
        throw std::runtime_error("디렉토리를 생성할 수 없습니다: " + dirpath + " (" + ec.message() + ")");
    }

    return Value::createNull();
}

/**
 * @brief 디렉토리_삭제(경로) - 디렉토리를 삭제 (하위 파일/디렉토리 모두 삭제)
 *
 * @param args 인자 배열
 *   - `[0]` 디렉토리 경로 (문자열)
 * @return null
 */
static Value builtin_디렉토리_삭제(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_삭제() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_삭제() 함수의 인자는 문자열(디렉토리 경로)이어야 합니다");
    }

    std::string dirpath = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(dirpath, security::FileOperation::DELETE)) {
        throw std::runtime_error("디렉토리 삭제 권한이 거부되었습니다: " + dirpath);
    }

    if (!std::filesystem::exists(dirpath)) {
        throw std::runtime_error("디렉토리가 존재하지 않습니다: " + dirpath);
    }

    std::filesystem::remove_all(dirpath);

    return Value::createNull();
}

/**
 * @brief 디렉토리_목록(경로) - 디렉토리 내 파일/디렉토리 목록을 배열로 반환
 *
 * @param args 인자 배열
 *   - `[0]` 디렉토리 경로 (문자열)
 * @return 파일/디렉토리 이름 배열
 */
static Value builtin_디렉토리_목록(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_목록() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_목록() 함수의 인자는 문자열(디렉토리 경로)이어야 합니다");
    }

    std::string dirpath = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(dirpath, security::FileOperation::READ)) {
        throw std::runtime_error("디렉토리 읽기 권한이 거부되었습니다: " + dirpath);
    }

    if (!std::filesystem::exists(dirpath)) {
        throw std::runtime_error("디렉토리가 존재하지 않습니다: " + dirpath);
    }

    if (!std::filesystem::is_directory(dirpath)) {
        throw std::runtime_error("경로가 디렉토리가 아닙니다: " + dirpath);
    }

    std::vector<Value> entries;

    for (const auto& entry : std::filesystem::directory_iterator(dirpath)) {
        entries.push_back(Value::createString(entry.path().filename().string()));
    }
    // 파일 시스템의 순회 순서는 플랫폼마다 다르므로 이름순으로 고정한다
    std::sort(entries.begin(), entries.end(),
              [](const Value& a, const Value& b) { return a.asString() < b.asString(); });

    return Value::createArray(entries);
}

/**
 * @brief 현재_디렉토리() - 현재 작업 디렉토리 경로를 반환
 *
 * @return 현재 작업 디렉토리 경로 (문자열)
 */
static Value builtin_현재_디렉토리(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("현재_디렉토리() 함수는 인자가 필요하지 않습니다");
    }

    std::string current_path = std::filesystem::current_path().string();

    return Value::createString(current_path);
}

/**
 * @brief 디렉토리_변경(경로) - 작업 디렉토리 변경
 */
static Value builtin_디렉토리_변경(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_변경(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_변경(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("디렉토리 변경 권한이 거부되었습니다: " + path);
    }

    try {
        std::filesystem::current_path(path);
        return Value::createBoolean(true);
    } catch (const std::exception& e) {
        throw std::runtime_error("디렉토리를 변경할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 디렉토리_나열(경로) - 디렉토리 내용 나열
 */
static Value builtin_디렉토리_나열(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_나열(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_나열(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("디렉토리 읽기 권한이 거부되었습니다: " + path);
    }

    try {
        std::vector<Value> entries;
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            entries.push_back(Value::createString(entry.path().filename().string()));
        }
        std::sort(entries.begin(), entries.end(),
                  [](const Value& a, const Value& b) { return a.asString() < b.asString(); });
        return Value::createArray(entries);
    } catch (const std::exception& e) {
        throw std::runtime_error("디렉토리를 나열할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 디렉토리인가(경로) - 디렉토리 여부 확인
 */
static Value builtin_디렉토리인가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리인가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리인가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("경로 조회 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::is_directory(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief 임시_디렉토리() - 임시 디렉토리 경로
 */
static Value builtin_임시_디렉토리(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("임시_디렉토리(): 인자가 필요하지 않습니다");
    }

    try {
        auto path = std::filesystem::temp_directory_path();
        return Value::createString(path.string());
    } catch (const std::exception& e) {
        throw std::runtime_error("임시 디렉토리를 읽을 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일_존재하는가(경로) - 파일 존재 여부
 */
static Value builtin_파일_존재하는가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_존재하는가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일_존재하는가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::exists(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief 파일_복사(출발, 목적) - 파일 복사
 */
static Value builtin_파일_복사(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_복사(출발, 목적): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("파일_복사(출발, 목적): 문자열 타입이어야 합니다");
    }

    std::string from = args[0].asString();
    std::string to = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(from, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + from);
    }
    if (!security::SecurityManager::checkFileAccess(to, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + to);
    }

    try {
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing);
        return Value::createBoolean(true);
    } catch (const std::exception& e) {
        throw std::runtime_error("파일을 복사할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일_이동(출발, 목적) - 파일 이동
 */
static Value builtin_파일_이동(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_이동(출발, 목적): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("파일_이동(출발, 목적): 문자열 타입이어야 합니다");
    }

    std::string from = args[0].asString();
    std::string to = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(from, security::FileOperation::DELETE)) {
        throw std::runtime_error("파일 삭제 권한이 거부되었습니다: " + from);
    }
    if (!security::SecurityManager::checkFileAccess(to, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + to);
    }
    // 도착 자리에 있던 파일이나 링크는 없어지므로 삭제 권한도 확인한다. 끝의 / 는 링크를 따라가게 하므로 떼고 본다
    const std::filesystem::path dest(to);
    std::error_code ec;
    if (std::filesystem::symlink_status(dest.has_filename() ? dest : dest.parent_path(), ec).type() !=
            std::filesystem::file_type::not_found &&
        !security::SecurityManager::checkFileAccess(to, security::FileOperation::DELETE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + to);
    }

    try {
        std::filesystem::rename(from, to);
        return Value::createBoolean(true);
    } catch (const std::exception& e) {
        throw std::runtime_error("파일을 이동할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일_크기(경로) - 파일 크기 (바이트)
 */
static Value builtin_파일_크기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_크기(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일_크기(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + path);
    }

    try {
        auto size = std::filesystem::file_size(path);
        return Value::createInteger(static_cast<int64_t>(size));
    } catch (const std::exception& e) {
        throw std::runtime_error("파일 크기를 읽을 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일인가(경로) - 일반 파일 여부
 */
static Value builtin_파일인가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일인가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일인가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("경로 조회 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::is_regular_file(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief 경로_결합(경로1, 경로2) - 경로 결합
 */
static Value builtin_경로_결합(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("경로_결합(경로1, 경로2): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("경로_결합(경로1, 경로2): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path1 = args[0].asString();
    std::filesystem::path path2 = args[1].asString();

    auto combined = path1 / path2;
    return Value::createString(combined.string());
}

/**
 * @brief 파일명_추출(경로) - 파일명 추출
 */
static Value builtin_파일명_추출(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일명_추출(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일명_추출(경로): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path = args[0].asString();
    return Value::createString(path.filename().string());
}

/**
 * @brief 확장자_추출(경로) - 확장자 추출
 */
static Value builtin_확장자_추출(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("확장자_추출(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("확장자_추출(경로): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path = args[0].asString();
    return Value::createString(path.extension().string());
}

/**
 * @brief 절대경로(경로) - 절대 경로 변환
 */
static Value builtin_절대경로(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("절대경로(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("절대경로(경로): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path = args[0].asString();

    try {
        auto abs = std::filesystem::absolute(path);
        return Value::createString(abs.string());
    } catch (const std::exception& e) {
        throw std::runtime_error("절대 경로를 계산할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 경로_존재하는가(경로) - 경로 존재 여부
 */
static Value builtin_경로_존재하는가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("경로_존재하는가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("경로_존재하는가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("경로 조회 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::exists(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

void registerFileBuiltins()
{
    // ========== 파일 I/O ==========
    Builtin::registerBuiltin("파일_읽기", builtin_파일_읽기);
    Builtin::registerBuiltin("파일_쓰기", builtin_파일_쓰기);
    Builtin::registerBuiltin("파일_바이트_읽기", builtin_파일_바이트_읽기);
    Builtin::registerBuiltin("파일_바이트_쓰기", builtin_파일_바이트_쓰기);
    Builtin::registerBuiltin("파일_추가", builtin_파일_추가);
    Builtin::registerBuiltin("파일_존재", builtin_파일_존재);
    Builtin::registerBuiltin("줄별_읽기", builtin_줄별_읽기);

    // ========== 디렉토리 ==========
    Builtin::registerBuiltin("현재_디렉토리", builtin_현재_디렉토리);
    Builtin::registerBuiltin("디렉토리_변경", builtin_디렉토리_변경);
    Builtin::registerBuiltin("디렉토리_생성", builtin_디렉토리_생성);
    Builtin::registerBuiltin("디렉토리_삭제", builtin_디렉토리_삭제);
    Builtin::registerBuiltin("디렉토리_목록", builtin_디렉토리_목록);
    Builtin::registerBuiltin("디렉토리_나열", builtin_디렉토리_나열);
    Builtin::registerBuiltin("디렉토리인가", builtin_디렉토리인가);
    Builtin::registerBuiltin("임시_디렉토리", builtin_임시_디렉토리);

    // ========== 파일 시스템 ==========
    Builtin::registerBuiltin("파일_존재하는가", builtin_파일_존재하는가);
    Builtin::registerBuiltin("파일_삭제", builtin_파일_삭제);
    Builtin::registerBuiltin("파일_복사", builtin_파일_복사);
    Builtin::registerBuiltin("파일_이동", builtin_파일_이동);
    Builtin::registerBuiltin("파일_크기", builtin_파일_크기);
    Builtin::registerBuiltin("파일인가", builtin_파일인가);

    // ========== 경로 ==========
    Builtin::registerBuiltin("경로_결합", builtin_경로_결합);
    Builtin::registerBuiltin("파일명_추출", builtin_파일명_추출);
    Builtin::registerBuiltin("확장자_추출", builtin_확장자_추출);
    Builtin::registerBuiltin("절대경로", builtin_절대경로);
    Builtin::registerBuiltin("경로_존재하는가", builtin_경로_존재하는가);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
