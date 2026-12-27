#pragma once

/**
 * @file RenamePlanner.h
 * @brief 심볼의 이름을 안전하게 바꿀 수 있는지 확인하고 고칠 자리를 정한다
 *
 * 편집기는 언어 서버가 돌려준 자리를 확인 없이 고친다. 그래서 프로그램의 뜻이 그대로라고
 * 확신할 수 있을 때만 자리를 돌려주고, 그렇지 않으면 이유를 돌려준다.
 */

#include "lsp/SymbolTable.h"
#include <string>
#include <vector>

namespace kingsejong {
namespace lsp {

/**
 * @struct RenamePlan
 * @brief 이름 바꾸기의 결과
 */
struct RenamePlan
{
    std::vector<Location> edits;  ///< 옛 이름이 시작하는 자리. 겹치지 않고 문서의 순서대로다
    std::string problem;          ///< 바꿀 수 없는 이유. 비어 있으면 edits 를 적용할 수 있다
};

/**
 * @brief 문서에 구문 오류가 있는지 본다
 * @param content 문서 본문
 * @return 오류가 있으면 이름을 바꿀 수 없는 이유, 없으면 빈 문자열
 *
 * planRename() 도 가장 먼저 이 검사를 한다. 오류가 있는 문서에서는 심볼을 찾지 못할 수
 * 있으므로, 심볼이 없을 때 그 이유를 알리려면 따로 부른다.
 */
std::string syntaxProblem(const std::string& content);

/**
 * @brief 심볼의 이름을 바꿀 때 고칠 자리를 정한다
 * @param content 문서 본문
 * @param uri 문서 URI (table 을 만들 때 쓴 것과 같아야 한다)
 * @param table 이 문서의 심볼 표
 * @param target 이름을 바꿀 심볼 (table 에 있는 것)
 * @param newName 새 이름
 * @return 고칠 자리, 또는 바꿀 수 없는 이유
 *
 * 구문 오류, 이름으로 쓸 수 없는 글, 클래스 멤버, 정의가 둘 이상인 이름, 문자열 보간에서
 * 쓰인 이름, 이미 쓰이는 새 이름, 어느 정의의 것인지 알 수 없는 곳을 차례로 보고, 끝으로
 * 바꾼 문서를 다시 읽어 바꾼 이름 말고는 그대로이고 정의를 잃은 이름이 없는지 확인한다.
 *
 * 함수 안에서 타입 없이 대입한 이름이 그 함수를 감싼 범위(전역 포함)에도 있으면 바꾸지 않는다. 실행할 때는 바깥
 * 변수에 쓰지만, 바깥 변수가 함수보다 뒤에 정의되면 심볼 표에는 두 변수로 적히기 때문이다. 타입을 적은 선언,
 * 매개변수, 다른 함수에만 있는 이름은 다른 변수이므로 바꾼다.
 */
RenamePlan planRename(const std::string& content, const std::string& uri, const SymbolTable& table,
                      const Symbol& target, const std::string& newName);

} // namespace lsp
} // namespace kingsejong
