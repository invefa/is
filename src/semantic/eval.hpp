#pragma once
#include "entity.hpp"
#include "diagnostics/result.hpp"

namespace islang {
Result<EntityId> evaluate(ValueUse use, Entities& entities);
}
