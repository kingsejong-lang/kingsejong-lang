/**
 * @file HttpBuiltins.cpp
 * @brief HTTP 클라이언트 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "security/NetworkSecurityManager.h"
#include <algorithm>
#include <cctype>
#include <stdexcept>

// HTTP 클라이언트 라이브러리
// cpp-httplib 은 32비트(wasm32)를 지원하지 않는다. 브라우저 빌드에서는 HTTP_* 내장 함수를 뺀다.
// Windows 에서 DELETE 매크로를 끌어오므로 저장소의 헤더보다 뒤에 포함한다.
#ifndef KINGSEJONG_WASM
#include "third_party/httplib.h"
#endif

namespace kingsejong {
namespace evaluator {
namespace builtins {

#ifndef KINGSEJONG_WASM
// ============================================================================
// HTTP 클라이언트 함수
// ============================================================================

/**
 * @brief 보안 검사를 거치며 HTTP 요청을 보내고, 리다이렉트도 hop 마다 다시 검사한다.
 *
 * httplib 의 set_follow_location(true) 는 Location 헤더를 검사 없이 따라가므로,
 * 공개 URL 이 사설 IP 로 리다이렉트되면 SSRF 차단이 무력화된다. 여기서는 직접
 * 따라가며 매 hop 의 URL 을 NetworkSecurityManager 에 묻는다. 301/302 뒤의 POST 와
 * 303 은 브라우저 관례대로 GET 으로 바뀐다.
 */
static httplib::Result performHttpRequest(std::string method, std::string url,
                                          const httplib::Headers& headers, std::string body)
{
    constexpr int kMaxRedirects = 5;
    for (int hop = 0;; ++hop) {
        if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
            throw std::runtime_error("접근이 차단된 URL입니다: " + url);
        }

        // URL 파싱 (http://host[:port]/path 형식)
        size_t scheme_pos = url.find("://");
        if (scheme_pos == std::string::npos) {
            throw std::runtime_error("잘못된 URL 형식입니다. http:// 또는 https://로 시작해야 합니다");
        }
        std::string scheme = url.substr(0, scheme_pos);
        size_t path_pos = url.find('/', scheme_pos + 3);
        std::string host = (path_pos == std::string::npos)
            ? url.substr(scheme_pos + 3)
            : url.substr(scheme_pos + 3, path_pos - (scheme_pos + 3));
        std::string path = (path_pos == std::string::npos) ? "/" : url.substr(path_pos);

        // HTTP 클라이언트 생성 (현재는 HTTP만 지원)
        if (scheme != "http") {
            throw std::runtime_error("현재는 HTTP만 지원합니다 (HTTPS는 향후 추가 예정)");
        }
        httplib::Client cli(host);
        cli.set_follow_location(false);

        // 본문 형식: 호출자가 Content-Type 헤더를 주면 그것을 쓰고(httplib 가 content_type 인자로
        // 덮어쓰지 않도록 헤더에서 뺀다), 없으면 application/json
        std::string content_type = "application/json";
        httplib::Headers request_headers;
        for (const auto& [name, value] : headers) {
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower == "content-type") {
                content_type = value;
            } else {
                request_headers.emplace(name, value);
            }
        }

        httplib::Result res;
        if (method == "GET") {
            res = cli.Get(path, headers);
        } else if (method == "POST") {
            res = cli.Post(path, request_headers, body, content_type);
        } else if (method == "PUT") {
            res = cli.Put(path, request_headers, body, content_type);
        } else if (method == "DELETE") {
            res = cli.Delete(path, headers);
        } else {
            throw std::runtime_error("지원하지 않는 HTTP 메서드: " + method);
        }
        if (!res) {
            throw std::runtime_error("HTTP 요청 실패");
        }

        int status = res->status;
        bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (!redirect || !res->has_header("Location")) {
            return res;
        }
        if (hop >= kMaxRedirects) {
            throw std::runtime_error("리다이렉트가 너무 많습니다: " + url);
        }
        std::string location = res->get_header_value("Location");
        if (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0) {
            url = location;
        } else if (!location.empty() && location[0] == '/') {
            url = scheme + "://" + host + location;
        } else {
            throw std::runtime_error("지원하지 않는 Location 헤더입니다: " + location);
        }
        if (status == 303 || ((status == 301 || status == 302) && method == "POST")) {
            method = "GET";
            body.clear();
        }
    }
}

/**
 * @brief HTTP_GET(URL) - HTTP GET 요청
 *
 * @param args 인자 배열
 *   - `[0]` URL (문자열)
 * @return 맵 { "상태": 상태코드, "본문": 응답본문, "헤더": 헤더맵 }
 */
static Value builtin_HTTP_GET(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("HTTP_GET(URL): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("HTTP_GET(URL): 문자열 타입이어야 합니다");
    }

    std::string url = args[0].asString();

    // 보안 검사
    if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
        throw std::runtime_error("HTTP_GET: 접근이 차단된 URL입니다: " + url);
    }

    try {
        httplib::Result res = performHttpRequest("GET", url, httplib::Headers{}, "");

        // 결과를 [["key", value], ...] 형태로 생성
        std::vector<Value> result;

        // 상태 코드
        std::vector<Value> status_pair;
        status_pair.push_back(Value::createString("상태"));
        status_pair.push_back(Value::createInteger(res->status));
        result.push_back(Value::createArray(status_pair));

        // 본문
        std::vector<Value> body_pair;
        body_pair.push_back(Value::createString("본문"));
        body_pair.push_back(Value::createString(res->body));
        result.push_back(Value::createArray(body_pair));

        // 헤더들을 배열로 변환
        std::vector<Value> headers_array;
        for (const auto& [key, val] : res->headers) {
            std::vector<Value> header_pair;
            header_pair.push_back(Value::createString(key));
            header_pair.push_back(Value::createString(val));
            headers_array.push_back(Value::createArray(header_pair));
        }

        std::vector<Value> headers_pair;
        headers_pair.push_back(Value::createString("헤더"));
        headers_pair.push_back(Value::createArray(headers_array));
        result.push_back(Value::createArray(headers_pair));

        return Value::createArray(result);
    } catch (const std::exception& e) {
        throw std::runtime_error("HTTP_GET 에러: " + std::string(e.what()));
    }
}

/**
 * @brief HTTP_POST(URL, 본문) - HTTP POST 요청
 *
 * @param args 인자 배열
 *   - `[0]` URL (문자열)
 *   - `[1]` 본문 (문자열)
 * @return 맵 { "상태": 상태코드, "본문": 응답본문, "헤더": 헤더맵 }
 */
static Value builtin_HTTP_POST(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("HTTP_POST(URL, 본문): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("HTTP_POST(URL, 본문): 문자열 타입이어야 합니다");
    }

    std::string url = args[0].asString();
    std::string body = args[1].asString();

    // 보안 검사
    if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
        throw std::runtime_error("HTTP_POST: 접근이 차단된 URL입니다: " + url);
    }

    try {
        httplib::Result res = performHttpRequest("POST", url, httplib::Headers{}, body);

        // 결과를 [["key", value], ...] 형태로 생성
        std::vector<Value> result;

        // 상태 코드
        std::vector<Value> status_pair;
        status_pair.push_back(Value::createString("상태"));
        status_pair.push_back(Value::createInteger(res->status));
        result.push_back(Value::createArray(status_pair));

        // 본문
        std::vector<Value> body_pair;
        body_pair.push_back(Value::createString("본문"));
        body_pair.push_back(Value::createString(res->body));
        result.push_back(Value::createArray(body_pair));

        // 헤더들을 배열로 변환
        std::vector<Value> headers_array;
        for (const auto& [key, val] : res->headers) {
            std::vector<Value> header_pair;
            header_pair.push_back(Value::createString(key));
            header_pair.push_back(Value::createString(val));
            headers_array.push_back(Value::createArray(header_pair));
        }

        std::vector<Value> headers_pair;
        headers_pair.push_back(Value::createString("헤더"));
        headers_pair.push_back(Value::createArray(headers_array));
        result.push_back(Value::createArray(headers_pair));

        return Value::createArray(result);
    } catch (const std::exception& e) {
        throw std::runtime_error("HTTP_POST 에러: " + std::string(e.what()));
    }
}

/**
 * @brief HTTP_요청(메서드, URL, 헤더맵, 본문) - 일반 HTTP 요청
 *
 * @param args 인자 배열
 *   - `[0]` 메서드 (문자열: "GET", "POST", "PUT", "DELETE" 등)
 *   - `[1]` URL (문자열)
 *   - `[2]` 헤더맵 (맵, 선택)
 *   - `[3]` 본문 (문자열, 선택)
 * @return 맵 { "상태": 상태코드, "본문": 응답본문, "헤더": 헤더맵 }
 */
static Value builtin_HTTP_요청(const std::vector<Value>& args)
{
    if (args.size() < 2 || args.size() > 4) {
        throw std::runtime_error("HTTP_요청(메서드, URL, [헤더], [본문]): 2-4개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("HTTP_요청: 메서드와 URL은 문자열이어야 합니다");
    }

    std::string method = args[0].asString();
    std::string url = args[1].asString();
    std::string body = "";

    // 보안 검사
    if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
        throw std::runtime_error("HTTP_요청: 접근이 차단된 URL입니다: " + url);
    }

    httplib::Headers headers;

    // 헤더 파싱 (선택) - [["key", "value"], ...] 형태의 배열
    if (args.size() >= 3 && args[2].isArray()) {
        auto header_array = args[2].asArray();
        for (const auto& pair : header_array) {
            if (pair.isArray() && pair.asArray().size() == 2) {
                auto pair_arr = pair.asArray();
                if (pair_arr[0].isString() && pair_arr[1].isString()) {
                    headers.emplace(pair_arr[0].asString(), pair_arr[1].asString());
                }
            }
        }
    }

    // 본문 파싱 (선택)
    if (args.size() >= 4 && args[3].isString()) {
        body = args[3].asString();
    }

    try {
        httplib::Result res = performHttpRequest(method, url, headers, body);

        // 결과를 [["key", value], ...] 형태로 생성
        std::vector<Value> result;

        // 상태 코드
        std::vector<Value> status_pair;
        status_pair.push_back(Value::createString("상태"));
        status_pair.push_back(Value::createInteger(res->status));
        result.push_back(Value::createArray(status_pair));

        // 본문
        std::vector<Value> body_pair;
        body_pair.push_back(Value::createString("본문"));
        body_pair.push_back(Value::createString(res->body));
        result.push_back(Value::createArray(body_pair));

        // 헤더들을 배열로 변환
        std::vector<Value> headers_array;
        for (const auto& [key, val] : res->headers) {
            std::vector<Value> header_pair;
            header_pair.push_back(Value::createString(key));
            header_pair.push_back(Value::createString(val));
            headers_array.push_back(Value::createArray(header_pair));
        }

        std::vector<Value> headers_pair;
        headers_pair.push_back(Value::createString("헤더"));
        headers_pair.push_back(Value::createArray(headers_array));
        result.push_back(Value::createArray(headers_pair));

        return Value::createArray(result);
    } catch (const std::exception& e) {
        throw std::runtime_error("HTTP_요청 에러: " + std::string(e.what()));
    }
}

#endif // KINGSEJONG_WASM

void registerHttpBuiltins()
{
    // ========== HTTP ==========
#ifndef KINGSEJONG_WASM
    Builtin::registerBuiltin("HTTP_GET", builtin_HTTP_GET);
    Builtin::registerBuiltin("HTTP_POST", builtin_HTTP_POST);
    Builtin::registerBuiltin("HTTP_요청", builtin_HTTP_요청);
#endif
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
