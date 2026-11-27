#pragma once
#include "base/arithmetic.hpp"
#include "semnode.hpp"

namespace islang {
struct BinaryExpr {
    BinaryOp op;
    Span     location;
    EntRef   lhs, rhs;
};

struct Read {
    CompentRef region;
};

struct Comparison {
    Relation relation;
    EntRef   lhs, rhs;
};

struct Conditional {
    EntRef condition, consequent, alternative;
};

struct FnCall {
    CompentRef          fn;
    std::vector<EntRef> arguments;
};

// constexpr is a property of an Expr under eval. It needs no separate payload.
using ExprAs = std::variant<Read, BinaryExpr, Comparison, Conditional, FnCall>;

struct Expr {
    CompentRef type;
    ExprAs     as;
};

} // namespace islang
