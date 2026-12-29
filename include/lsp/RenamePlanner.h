#pragma once

/**
 * @file RenamePlanner.h
 * @brief 커서가 가리키는 이름을 안전하게 바꿀 수 있는지 확인하고 고칠 자리를 정한다
 *
 * 편집기는 언어 서버가 돌려준 자리를 확인 없이 고친다. 그래서 프로그램의 뜻이 그대로라고
 * 확신할 수 있을 때만 자리를 돌려주고, 그렇지 않으면 이유를 돌려준다.
 */

#include "lsp/SymbolTable.h"
#include <functional>
#include <string>
#include <vector>

namespace kingsejong {
namespace lsp {

/// 가져오기의 모듈 경로를 실제 파일 경로로 바꾸는 함수 (module::ModuleLoader::resolvePath 와 같은 인자)
using ModuleResolver = std::function<std::string(const std::string& modulePath, const std::string& fromFile)>;

/**
 * @struct RenamePlan
 * @brief 이름 바꾸기의 결과
 *
 * problem 이 비어 있고 edits 도 비어 있으면 커서 자리에 바꿀 이름이 없다.
 */
struct RenamePlan
{
    std::string name;             ///< 옛 이름
    std::vector<Location> edits;  ///< 옛 이름이 시작하는 자리. 겹치지 않고 문서의 순서대로다
    std::string problem;          ///< 바꿀 수 없는 이유. 비어 있으면 edits 를 적용할 수 있다
};

/**
 * @brief 커서가 가리키는 이름을 바꿀 때 고칠 자리를 정한다
 * @param content 문서 본문
 * @param uri 문서 URI (가져온 모듈을 찾는 기준이기도 하다)
 * @param line 커서의 줄 (0부터 센다)
 * @param character 커서의 UTF-16 열 (0부터 센다)
 * @param newName 새 이름
 * @param resolve 가져온 모듈의 파일을 찾는 함수
 * @return 고칠 자리, 또는 바꿀 수 없는 이유
 *
 * 문서의 토큰에서 커서의 이름과 같은 변수일 수 있는 자리를 모두 모아 함께 바꾼다. 다른 변수라고 확실히 말할 수
 * 있는 자리만 뺀다. 매개변수, 반복 변수, 오류 변수, 함수에서 처음 나오는 자리가 타입 선언인 이름은 그 함수나
 * 본문의 것이고, 함수 밖에 없는 이름은 함수마다 다른 변수다. 타입 없이 대입한 이름은 함수 밖에도 있으면 함께
 * 바꾼다.
 *
 * 구문 오류, 이름으로 쓸 수 없거나 이미 쓰이는 새 이름, 실행기나 가져온 모듈의 이름, 클래스 멤버, 문자열
 * 보간에서 쓰인 이름, 정의가 없는 이름은 바꾸지 않는다. 끝으로 바꾼 문서를 다시 읽어 바꾼 이름 말고는
 * 그대로인지 확인한다.
 */
RenamePlan planRename(const std::string& content, const std::string& uri, int line, int character,
                      const std::string& newName, const ModuleResolver& resolve);

} // namespace lsp
} // namespace kingsejong
