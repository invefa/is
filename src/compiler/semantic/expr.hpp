#pragma once
#include "base/arithmetic.hpp"
#include "semnode.hpp"

namespace islang {
struct BinaryExpr {
    BinaryOp op;
    Span     location;
    EntRef   lhs, rhs;
};

struct Update {
    BinaryOp op;
    EntRef    target, operand;
    bool      old_value;
};

struct AssignmentExpr {
    SemTree program;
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

struct MatchArm {
    std::optional<std::size_t> ordinal;
    std::optional<CompentRef>  binding;
    EntRef                     value;
};

struct Match {
    EntRef                subject;
    std::vector<MatchArm> arms;
};

struct SliceRange {
    EntRef                base;
    std::optional<EntRef> lower, upper;
};

struct Length {
    EntRef operand;
};

struct Address {
    EntRef place;
};

struct Assert {
    EntRef condition;
};

struct While {
    std::optional<EntRef> condition;
    EntRef                body, alternative;
    std::optional<ExitId> target;
};

struct Exit {
    ExitKind kind;
    ExitId   target;
    EntRef   value;
};

struct FnCall {
    EntRef              callee;
    std::vector<EntRef> arguments;
};

// constexpr is a property of an Expr under eval. It needs no separate payload.
using ExprAs = std::variant<Read, BinaryExpr, Update, Assign, AssignmentExpr, Comparison, Conditional,
                            Match, SliceRange, Length, Address, Assert, While, Exit, FnCall>;

struct Expr {
    CompentRef type;
    ExprAs     as;
};

} // namespace islang
