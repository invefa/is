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
    bool     boolean_xor{};
};

struct SpanStride {
    EntRef        high, low;
    std::uint64_t stride;
};

enum class LogicalOperator { none, short_and, short_or, bit_and, bit_or };

constexpr LogicalOperator logical_operator(std::string_view op) {
    if (op == "&&") return LogicalOperator::short_and;
    if (op == "||") return LogicalOperator::short_or;
    if (op == "&") return LogicalOperator::bit_and;
    if (op == "|") return LogicalOperator::bit_or;
    return LogicalOperator::none;
}

struct Conditional {
    EntRef condition, consequent, alternative;
    LogicalOperator operation{};
};

struct Match {
    SemTree program;
};

struct EnumComponent {
    EntRef subject;
    bool tag;
};

struct SliceRange {
    EntRef                base;
    std::optional<EntRef> lower, upper;
    bool bounds_proven{};
};

struct Length {
    EntRef operand;
};

struct Address {
    EntRef place;
    bool   writable;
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
using ExprAs = std::variant<Read, BinaryExpr, Update, Assign, AssignmentExpr, Comparison, SpanStride, Conditional,
                            Match, EnumComponent, SliceRange, Length, Address, Assert, While, Exit, FnCall>;

struct Expr {
    CompentRef type;
    ExprAs     as;
};

} // namespace islang
