#pragma once
#include "expr.hpp"
#include "base/value.hpp"
#include "semnode.hpp"
#include "scope.hpp"
#include "compiler/parser/astnode.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct Basetype {
    ValueType type;
};

struct Literal {
    std::variant<std::int32_t, bool> value;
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

struct Tuple {
    std::vector<CompentRef> parts;
    bool                    operator==(const Tuple&) const = default;
};

struct Array {
    CompentRef                element;
    std::vector<std::int32_t> shape;
    bool                      operator==(const Array&) const = default;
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

struct Type {
    CompentRef underlying;
};

struct Struct {
    std::vector<CompentRef> fields;
    Bindings                members;
};

struct Union {
    std::vector<CompentRef> regions;
    Bindings                members;
};

struct EnumVariant {
    CompentRef  owner;
    std::size_t index;
    CompentRef  payload;
};

struct Enum {
    Bindings variants;
};

struct Scope {
    SemTree body;
};

using Compent =
    std::variant<Basetype, Literal, Unit, Region, Expr, Struct, Union, Enum, EnumVariant, Scope,
                 Name, ConstScope, Space, Tuple, Array, Type, FnType, FnProto, Fn>;
} // namespace islang
