#pragma once
#include "compent_ref.hpp"
#include "compiler/lexer/location.hpp"
#include <optional>
#include <vector>

namespace islang {
enum class OccurrenceRole { binding, parameter, member, reference, expression, definition };

struct Occurrence {
    Span           range;
    CompentRef     entity;
    OccurrenceRole role;
    std::optional<Span> declaration;
};

using Occurrences = std::vector<Occurrence>;
} // namespace islang
