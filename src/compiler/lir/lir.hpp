#pragma once
#include "base/arithmetic.hpp"
#include "base/linkage.hpp"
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

struct MakeProduct {
    std::vector<ValueType> parts;
};

struct MakeSlice {
    bool lower, upper;
};

struct Length {};

struct Address {
    std::size_t slot, depth;
    bool        writable, is_static;
};

struct OffsetAddress {
    std::size_t depth;
};

enum class UnionOp { make, read, write, write_pointer };

struct UnionAccess {
    UnionOp     operation;
    ValueType   member;
    std::size_t depth{};
};

struct ReadPointer {};
struct WritePointer {};

struct Initialized {
    std::size_t slot;
};

struct CloseLocal {
    std::size_t slot;
};

struct ArrayGet {};

struct ArraySet {
    std::size_t depth;
};

struct Assert {};

struct FnValue {
    std::size_t fn;
    std::vector<std::size_t> captures;
};

struct IndirectCall {
    std::size_t arguments;
};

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
                        Assert, FnValue, FnCall, IndirectCall, MarkStack, UnwindStack, Return, MakeArray, MakeProduct, MakeSlice, Length,
                        Address, OffsetAddress, UnionAccess, ReadPointer, WritePointer, CloseLocal, Initialized,
                        ArrayGet, ArraySet>;

struct Lir {
    Op   op;
    Span span;
};

// Jump targets index the operations in this fn.
struct Fn {
    std::size_t      slots{};
    std::vector<Lir> code;
    std::size_t      parameters{};
    std::size_t      captures{};
};

struct Module {
    Fn                  entry;
    std::vector<Fn>     fns;
    std::vector<Scalar> static_initializers;
    std::vector<NativeExport> native_exports;
};
} // namespace islang::lir
