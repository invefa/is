#pragma once
#include "diagnostics/diagnostic.hpp"
#include "environment.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct ValueUse { EntityId id; SourceSpan span; };
enum class BinaryOp { add, subtract, multiply, divide };
struct BinaryExpr { BinaryOp op; SourceSpan location; ValueUse lhs, rhs; };
struct I32Type {};
struct Unit {};
struct Region {
    EntityId type;
    bool writable;
    std::optional<ValueUse> initial;
};
struct Structure {
    std::vector<EntityId> fields;
    Bindings members;
};
struct Declare { ValueUse region; };
struct Assign { ValueUse target, source; };
struct Evaluate { ValueUse value; };
using Statement = std::variant<Declare, Assign, Evaluate>;
struct Scope {
    std::vector<Statement> statements;
    std::optional<ValueUse> tail;
};
using Entity = std::variant<I32Type, Unit, std::int32_t, Region, BinaryExpr, Structure, Scope>;
enum class ValueKind { i32, unit, unavailable };

class Entities {
    std::vector<Entity> entries{I32Type{}, Unit{}};
    std::map<std::int32_t, EntityId> integers;
    bool equivalent(const Structure& a, const Structure& b) const;
public:
    static constexpr EntityId i32_type{0};
    static constexpr EntityId unit{1};
    const Entity& operator[](EntityId id) const { return entries[static_cast<std::size_t>(id)]; }
    EntityId add(Entity value);
    EntityId integer(std::int32_t value);
    EntityId structure(Structure value);
    ValueKind value_kind(EntityId id) const;
};
}
