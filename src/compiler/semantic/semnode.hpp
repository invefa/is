#pragma once
#include "compent_ref.hpp"
#include "base/control.hpp"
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
    EntRef                region;
    std::optional<EntRef> initial;
    bool                 components{};
};

struct Assign {
    EntRef target, source;
    bool   initializing{};
};

struct Default {
    EntRef target, source;
};

struct Finish {
    EntRef instance;
};

struct DoStmt {
    EntRef value;
};

struct Defer {
    EntRef value;
};

using SemNode = std::variant<Declare, Assign, Default, Finish, DoStmt, Defer>;

struct SemTree {
    std::vector<SemNode>  statements;
    std::optional<EntRef> tail;
    std::optional<ExitId> done_target;
    CompentRef            result;
};

} // namespace islang
