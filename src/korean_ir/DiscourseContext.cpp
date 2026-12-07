/**
 * @file DiscourseContext.cpp
 * @brief Implementation of DiscourseContext state reset.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/DiscourseContext.h"

namespace kingsejong {
namespace korean_ir {

void DiscourseContext::reset()
{
    topic.reset();
    lastResult.reset();
    lastPatient.reset();
    loopEntity.reset();
    definedPredicates.clear();
    definedProcedures.clear();
    definedIdentifiers.clear();
}

} // namespace korean_ir
} // namespace kingsejong
