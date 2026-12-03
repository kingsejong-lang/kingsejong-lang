/**
 * @file DiscourseContext.cpp
 * @brief Implementation of Centering-Theory discourse context reset behavior.
 * @author KingSejong Team
 * @date 2026-12-02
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
}

} // namespace korean_ir
} // namespace kingsejong
