#include "entity.hpp"
#include <algorithm>

namespace islang {
EntityId Entities::add(Entity value) {
    auto id = EntityId{entries.size()};
    entries.push_back(std::move(value));
    return id;
}

EntityId Entities::integer(std::int32_t value) {
    auto [entry, fresh] = integers.try_emplace(value);
    if (fresh)
        entry->second = add(value);
    return entry->second;
}

bool Entities::is_type(EntityId id) const {
    const auto& type = (*this)[id];
    return id == i32_type || id == bool_type || id == unit ||
           std::holds_alternative<Structure>(type) || std::holds_alternative<TupleType>(type) ||
           std::holds_alternative<ArrayType>(type) || std::holds_alternative<NominalType>(type) ||
           std::holds_alternative<FunctionType>(type);
}

ValueKind Entities::kind_of_type(EntityId id) {
    if (id == i32_type)
        return ValueKind::i32;
    if (id == bool_type)
        return ValueKind::boolean;
    if (id == unit)
        return ValueKind::unit;
    return ValueKind::unavailable;
}

ValueKind Entities::value_kind(EntityId id) const {
    const auto& entity = (*this)[id];
    if (auto call = std::get_if<Call>(&entity)) {
        auto signature = std::get<Function>((*this)[call->function]).signature;
        auto result    = std::get<FunctionType>((*this)[signature]).result;
        return kind_of_type(result);
    }
    if (auto scope = std::get_if<Scope>(&entity))
        return scope->tail ? value_kind(scope->tail->id) : ValueKind::unit;
    if (std::holds_alternative<Unit>(entity))
        return ValueKind::unit;
    if (auto region = std::get_if<Region>(&entity)) {
        auto kind = kind_of_type(region->type);
        return kind == ValueKind::unit ? ValueKind::unavailable : kind;
    }
    if (auto read = std::get_if<Read>(&entity))
        return value_kind(read->region);
    if (auto branch = std::get_if<Conditional>(&entity))
        return value_kind(branch->consequent.id);
    if (std::holds_alternative<bool>(entity) || std::holds_alternative<Comparison>(entity))
        return ValueKind::boolean;
    if (std::holds_alternative<BinaryExpr>(entity) || std::holds_alternative<std::int32_t>(entity))
        return ValueKind::i32;
    return ValueKind::unavailable;
}

bool Entities::equivalent(const Structure& left, const Structure& right) const {
    if (left.fields.size() != right.fields.size() || left.members.size() != right.members.size())
        return false;

    for (std::size_t i = 0; i < left.fields.size(); ++i) {
        const auto& lhs = std::get<Region>((*this)[left.fields[i]]);
        const auto& rhs = std::get<Region>((*this)[right.fields[i]]);

        if (lhs.type != rhs.type || lhs.writable != rhs.writable)
            return false;
        if (lhs.initial.has_value() != rhs.initial.has_value())
            return false;
        if (lhs.initial && lhs.initial->id != rhs.initial->id)
            return false;
    }

    for (std::size_t i = 0; i < left.members.size(); ++i) {
        const auto& [left_name, left_target]   = left.members[i];
        const auto& [right_name, right_target] = right.members[i];
        if (left_name != right_name)
            return false;

        // Internal aliases correspond by field position. External references retain their identity.
        auto expected = left_target;
        auto field    = std::find(left.fields.begin(), left.fields.end(), left_target);
        if (field != left.fields.end())
            expected = right.fields[field - left.fields.begin()];
        if (expected != right_target)
            return false;
    }
    return true;
}

EntityId Entities::structure(Structure value) {
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (auto other = std::get_if<Structure>(&entries[i]); other && equivalent(*other, value))
            return EntityId{i};
    return add(std::move(value));
}
} // namespace islang
