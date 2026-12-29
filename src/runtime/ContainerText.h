#pragma once

/**
 * @file ContainerText.h
 * @brief 배열·딕셔너리·프로미스의 문자열 표현
 */

#include <string>

namespace kingsejong {
namespace evaluator {

class Value;

/**
 * @brief 배열·딕셔너리·끝난 Promise 를 글자로 바꾼다. 자기 조상을 다시 만나면 줄여 쓴다
 * @param root 배열, 딕셔너리, 끝난 Promise 가운데 하나
 * @return 문자열 표현
 *
 * 재귀하지 않으므로 중첩 깊이에 한도가 없다. 순환을 만나면 배열은 `[...]`, 딕셔너리는 `{...}`,
 * Promise 는 `프로미스<...>` 로 쓴다. 순환이 아닌 공유(같은 배열을 두 번 담은 배열)는 두 번 다 쓴다.
 */
std::string containerText(const Value& root);

} // namespace evaluator
} // namespace kingsejong
