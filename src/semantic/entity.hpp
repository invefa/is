#pragma once
#include "base/arithmetic.hpp"
#include "diagnostics/diagnostic.hpp"
#include "environment.hpp"
#include "syntax/tree.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct ValueUse {
    EntityId   id;
    SourceSpan span;
};

struct BinaryExpr {
    BinaryOp   op;
    SourceSpan location;
    ValueUse   lhs, rhs;
};

struct Read {
    EntityId region;
};

struct I32Type {};

struct BoolType {};

struct Comparison {
    Relation relation;
    ValueUse lhs, rhs;
};

struct Conditional {
    ValueUse condition, consequent, alternative;
};

struct Unit {};

struct Region {
    EntityId                type;
    bool                    writable;
    std::optional<ValueUse> initial;
};

struct NameEntity {
    std::string             spelling;
    std::optional<EntityId> target;
};

struct ConstScope {
    std::shared_ptr<const syntax::Tree> source;
    syntax::Ref                         definition;
    Bindings                            captures;
    std::optional<EntityId>             result;
    bool                                active{};
};

struct Space {
    Bindings exports;
};

struct TupleType {
    std::vector<EntityId> parts;
    bool                  operator==(const TupleType&) const = default;
};

struct ArrayType {
    EntityId                  element;
    std::vector<std::int32_t> shape;
    bool                      operator==(const ArrayType&) const = default;
};

struct FunctionType {
    std::vector<EntityId> parameters;
    EntityId              result;
    bool                  operator==(const FunctionType&) const = default;
};

struct Prototype {
    EntityId                 signature;
    std::vector<std::string> names;
};

struct Function {
    EntityId                signature;
    std::vector<EntityId>   parameters;
    std::optional<ValueUse> body;
};

struct Call {
    EntityId              function;
    std::vector<ValueUse> arguments;
};

struct NominalType {
    EntityId underlying;
};

struct Structure {
    std::vector<EntityId> fields;
    Bindings              members;
};

struct Declare {
    ValueUse region;
};

struct Assign {
    ValueUse target, source;
};

struct Evaluate {
    ValueUse value;
};

using Statement = std::variant<Declare, Assign, Evaluate>;

struct Scope {
    std::vector<Statement>  statements;
    std::optional<ValueUse> tail;
};

using Entity =
    std::variant<BoolType, bool, Comparison, Conditional, I32Type, Unit, std::int32_t, Region, Read,
                 BinaryExpr, Structure, Scope, NameEntity, ConstScope, Space, TupleType, ArrayType,
                 NominalType, FunctionType, Prototype, Function, Call>;
enum class ValueKind { i32, boolean, unit, unavailable };

class Entities {
    std::vector<Entity>              entries{I32Type{}, Unit{}, BoolType{}, false, true};
    std::map<std::int32_t, EntityId> integers;
    bool equivalent(const Structure& left, const Structure& right) const;

public:
    static constexpr EntityId i32_type{0};
    static constexpr EntityId unit{1};
    static constexpr EntityId bool_type{2};

    static constexpr EntityId boolean(bool value) {
        return value ? EntityId{4} : EntityId{3};
    }

    static ValueKind kind_of_type(EntityId id);

    const Entity& operator[](EntityId id) const {
        return entries[static_cast<std::size_t>(id)];
    }

    EntityId add(Entity value);

    void bind_name(EntityId id, EntityId target) {
        std::get<NameEntity>(entries[static_cast<std::size_t>(id)]).target = target;
    }

    void complete_function(EntityId id, ValueUse body) {
        std::get<Function>(entries[static_cast<std::size_t>(id)]).body = body;
    }

    ConstScope& construction(EntityId id) {
        return std::get<ConstScope>(entries[static_cast<std::size_t>(id)]);
    }

    EntityId integer(std::int32_t value);
    bool     is_type(EntityId id) const;

    template <class T> EntityId intern_type(T type) {
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (auto prior = std::get_if<T>(&entries[i]); prior && *prior == type)
                return EntityId{i};
        return add(std::move(type));
    }

    EntityId  structure(Structure value);
    ValueKind value_kind(EntityId id) const;
};
} // namespace islang
