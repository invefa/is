#pragma once
#include "base/arithmetic.hpp"
#include "semnode.hpp"
#include "scope.hpp"
#include "compiler/parser/astnode.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct BinaryExpr {
    BinaryOp op;
    Span     location;
    EntRef   lhs, rhs;
};

struct Read {
    CompentRef region;
};

struct I32Type {};

struct BoolType {};

struct Comparison {
    Relation relation;
    EntRef   lhs, rhs;
};

struct Conditional {
    EntRef condition, consequent, alternative;
};

struct Unit {};

struct Region {
    CompentRef            type;
    bool                  writable;
    std::optional<EntRef> initial;
};

struct Name {
    std::string               spelling;
    std::optional<CompentRef> target;
};

struct ConstScope {
    std::shared_ptr<const parser::Parsent> source;
    parser::ParsentRef                     definition;
    Bindings                               captures;
    std::optional<CompentRef>              result;
    bool                                   active{};
};

struct Space {
    Bindings exports;
};

struct TupleType {
    std::vector<CompentRef> parts;
    bool                    operator==(const TupleType&) const = default;
};

struct ArrayType {
    CompentRef                element;
    std::vector<std::int32_t> shape;
    bool                      operator==(const ArrayType&) const = default;
};

struct FnType {
    std::vector<CompentRef> parameters;
    CompentRef              result;
    bool                    operator==(const FnType&) const = default;
};

struct FnProto {
    CompentRef               signature;
    std::vector<std::string> names;
};

struct Fn {
    CompentRef              signature;
    std::vector<CompentRef> parameters;
    std::optional<EntRef>   body;
};

struct FnCall {
    CompentRef          function;
    std::vector<EntRef> arguments;
};

struct NominalType {
    CompentRef underlying;
};

struct Struct {
    std::vector<CompentRef> fields;
    Bindings                members;
};

struct Scope {
    SemTree body;
};

using Compent = std::variant<BoolType, bool, Comparison, Conditional, I32Type, Unit, std::int32_t,
                             Region, Read, BinaryExpr, Struct, Scope, Name, ConstScope, Space,
                             TupleType, ArrayType, NominalType, FnType, FnProto, Fn, FnCall>;

} // namespace islang
