#pragma once
#include "base/arithmetic.hpp"
#include "base/value.hpp"
#include "compiler/lexer/location.hpp"
#include <cstdint>
#include <variant>
#include <vector>

namespace islang::lir {
struct Push {
    Scalar value;
};

struct LdV {
    std::size_t slot;
};

struct StV {
    std::size_t slot;
};

struct LdStatic {
    std::size_t slot;
};

struct StStatic {
    std::size_t slot;
};

struct BinOp {
    BinaryOp  op;
    ValueType type;
};

struct Compare {
    Relation op;
    ValueType type;
};

struct Jump {
    std::size_t target;
};

struct JumpFalse {
    std::size_t target;
};

struct Drop {};

struct MakeArray {
    ValueType   element;
    std::size_t count;
};

struct ArrayGet {};

struct ArraySet {
    std::size_t depth;
};

struct Assert {};

struct FnCall {
    std::size_t fn;
};

struct MarkStack {
    std::size_t slot;
};

struct UnwindStack {
    std::size_t slot;
    bool        keep_value;
};

struct Return {
    ValueType type;
};

using Op = std::variant<Push, LdV, StV, LdStatic, StStatic, BinOp, Compare, Jump, JumpFalse, Drop,
                        Assert, FnCall, MarkStack, UnwindStack, Return, MakeArray, ArrayGet, ArraySet>;

struct Lir {
    Op   op;
    Span span;
};

// Jump targets index the operations in this fn.
struct Fn {
    std::size_t      slots{};
    std::vector<Lir> code;
    std::size_t      parameters{};
};

struct Module {
    Fn                  entry;
    std::vector<Fn>     fns;
    std::vector<Scalar> static_initializers;
};
} // namespace islang::lir
