#pragma once
#include "base/arithmetic.hpp"
#include "base/value.hpp"
#include "compiler/lexer/location.hpp"
#include <cstdint>
#include <variant>
#include <vector>

namespace islang::lir {
struct Push {
    std::variant<std::int32_t, bool> value;
};

struct LdV {
    std::size_t slot;
};

struct StV {
    std::size_t slot;
};

struct BinOp {
    BinaryOp op; // Currently the integer operations take i32 operands.
};

struct Compare {
    Relation op;
};

struct Jump {
    std::size_t target;
};

struct JumpFalse {
    std::size_t target;
};

struct Drop {};

struct FnCall {
    std::size_t function;
};

struct Return {
    ValueType type;
};

using Op = std::variant<Push, LdV, StV, BinOp, Compare, Jump, JumpFalse, Drop, FnCall, Return>;

struct Lir {
    Op   op;
    Span span;
};

// Jump targets index the operations in this function.
struct Fn {
    std::size_t      slots{};
    std::vector<Lir> code;
    std::size_t      parameters{};
};

struct Module {
    Fn              entry;
    std::vector<Fn> functions;
};
} // namespace islang::lir
