#pragma once
#include "base/arithmetic.hpp"
#include "base/linkage.hpp"
#include "base/value.hpp"
#include "compiler/lexer/location.hpp"
#include <cstdint>
#include <map>
#include <optional>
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

struct SpanStride {
    ValueType type;
};

struct Drop {};

struct MakeArray {
    ValueType   element;
    std::size_t count;
};

struct MakeProduct {
    std::vector<ValueType> parts;
};

struct Uninitialized {};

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

struct ReadOnlyAddress {};

enum class UnionOp { make, read, write, address };

struct UnionAccess {
    UnionOp     operation;
    ValueType   member;
    std::size_t depth{};
};

struct ReadPointer { bool carries_address{}; };
struct WritePointer {};

struct Initialized {
    std::size_t slot, depth{};
};

struct CloseLocal {
    std::size_t slot;
};

struct ArrayGet { bool carries_address{true}; };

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
    std::optional<std::size_t> known{};
    ValueType result{ValueType::unit};
    bool carries_address{};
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

using Op = std::variant<Push, LdV, StV, LdStatic, StStatic, BinOp, Compare, SpanStride, Drop,
                        Assert, FnValue, FnCall, IndirectCall, MarkStack, UnwindStack, MakeArray,
                        MakeProduct, Uninitialized, MakeSlice, Length,
                        Address, OffsetAddress, ReadOnlyAddress, UnionAccess, ReadPointer, WritePointer, CloseLocal, Initialized,
                        ArrayGet, ArraySet>;

struct Lir {
    Op   op;
    Span span;
};

enum class BlockId : std::size_t {};

struct Jump {
    BlockId target;
};

struct Branch {
    BlockId consequent, alternative;
};

struct Return {
    ValueType type;
};

struct Unreachable {};

struct Terminator {
    std::variant<Jump, Branch, Return, Unreachable> op;
    Span span;
};

struct Block {
    BlockId id;
    std::vector<Lir> code;
    std::optional<Terminator> terminator;
};

struct Fn {
    std::size_t        slots{};
    // Starts with the entry block. Block IDs are local to the function.
    std::vector<Block> blocks;
    std::size_t        parameters{};
    std::size_t        captures{};
    // Source storage slots only; temporaries do not own an addressable place.
    std::map<std::size_t, std::size_t> local_depths;
    std::vector<bool> address_parameters;
    ValueType         result{ValueType::unit};
};

struct Module {
    Fn                  entry;
    std::vector<Fn>     fns;
    std::vector<Scalar> static_initializers;
    std::vector<NativeExport> native_exports;
};
} // namespace islang::lir
