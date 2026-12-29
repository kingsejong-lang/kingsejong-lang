/**
 * @file LspCommand.cpp
 * @brief LSP 서버 모드(--lsp) 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/LspCommand.h"

#include "lsp/JsonRpc.h"
#include "lsp/LanguageServer.h"
#include <exception>
#include <iostream>
#include <string>

namespace kingsejong {
namespace cli {

int runLspServer()
{
    using namespace kingsejong::lsp;

    try
    {
        LanguageServer server;
        JsonRpc jsonRpc;

        // stdin에서 메시지를 읽고 stdout으로 응답 전송
        while (true)
        {
            try
            {
                // JSON-RPC 메시지 읽기 (Content-Length 헤더 포함)
                auto request = jsonRpc.readMessage(std::cin);

                // 요청 처리
                auto response = server.handleRequest(request);

                // 응답 전송 (notification이면 빈 응답)
                if (!response.is_null())
                {
                    jsonRpc.writeMessage(std::cout, response);
                }

                // 처리 중 쌓인 서버 알림 (publishDiagnostics 등) 전송
                for (const auto& notification : server.takePendingNotifications())
                {
                    jsonRpc.writeMessage(std::cout, notification);
                }

                // exit 메서드 처리 시 종료. JSON 끼리 비교하면 GCC 13 의 -O3 가 잘못된 array-bounds 경고를 내므로 문자열로 비교한다
                if (request.contains("method") && request["method"].is_string() &&
                    request["method"].get_ref<const std::string&>() == "exit")
                {
                    break;
                }
            }
            catch (const std::exception& e)
            {
                // 메시지 파싱 실패 시 에러 응답
                std::cerr << "LSP Error: " << e.what() << "\n";
                // EOF 또는 치명적 에러 시 종료
                if (std::cin.eof())
                {
                    break;
                }
            }
        }

        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "LSP Server Error: " << e.what() << "\n";
        return 1;
    }
}

} // namespace cli
} // namespace kingsejong
