#pragma once
#include "compent_ref.hpp"
#include "compiler/lexer/location.hpp"
#include <vector>

namespace islang {
enum class OccurrenceRole { binding, parameter, member, reference, expression, definition };

struct Occurrence {
    Span           range;
    CompentRef     entity;
    OccurrenceRole role;
};

using Occurrences = std::vector<Occurrence>;
} // namespace islang
