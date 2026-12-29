#pragma once

/**
 * @file SchemaPath.h
 * @brief 워크플로우 도메인 스키마의 기본 위치
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <string>

namespace kingsejong {
namespace cli {

/**
 * @brief 옵션으로 받지 않은 도메인 스키마를 정해진 위치에서 차례로 찾는다.
 * @return 처음 찾은 schema.json 의 경로 (없으면 빈 문자열)
 */
std::string resolveDefaultSchemaPath();

} // namespace cli
} // namespace kingsejong
