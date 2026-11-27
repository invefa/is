#pragma once
#include "compent_ref.hpp"
#include "compiler/lexer/location.hpp"
#include <optional>
#include <variant>
#include <vector>

namespace islang {
// A resolved semantic reference carries the source span of this use.
struct EntRef {
    CompentRef id;
    Span       span;
};

struct Declare {
    EntRef region;
};

struct Assign {
    EntRef target, source;
};

struct DoStmt {
    EntRef value;
};

using SemNode = std::variant<Declare, Assign, DoStmt>;

struct SemTree {
    std::vector<SemNode>  statements;
    std::optional<EntRef> tail;
};

} // namespace islang
