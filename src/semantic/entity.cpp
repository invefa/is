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
    if (fresh) entry->second = add(value);
    return entry->second;
}

bool Entities::is_type(EntityId id) const {
    const auto& type = (*this)[id];
    return id == i32_type || id == bool_type || id == unit || std::holds_alternative<Structure>(type) ||
           std::holds_alternative<TupleType>(type) || std::holds_alternative<ArrayType>(type) ||
           std::holds_alternative<NominalType>(type) || std::holds_alternative<FunctionType>(type);
}

ValueKind Entities::kind_of_type(EntityId id) {
    if (id == i32_type) return ValueKind::i32;
    if (id == bool_type) return ValueKind::boolean;
    if (id == unit) return ValueKind::unit;
    return ValueKind::unavailable;
}

ValueKind Entities::value_kind(EntityId id) const {
    const auto& entity = (*this)[id];
    if (auto call = std::get_if<Call>(&entity)) {
        auto signature = std::get<Function>((*this)[call->function]).signature;
        auto result = std::get<FunctionType>((*this)[signature]).result;
        return kind_of_type(result);
    }
    if (auto scope = std::get_if<Scope>(&entity))
        return scope->tail ? value_kind(scope->tail->id) : ValueKind::unit;
    if (std::holds_alternative<Unit>(entity)) return ValueKind::unit;
    if (auto region = std::get_if<Region>(&entity)) {
        auto kind = kind_of_type(region->type);
        return kind == ValueKind::unit ? ValueKind::unavailable : kind;
    }
    if (auto read = std::get_if<Read>(&entity)) return value_kind(read->region);
    if (auto branch = std::get_if<Conditional>(&entity)) return value_kind(branch->consequent.id);
    if (std::holds_alternative<bool>(entity) || std::holds_alternative<Comparison>(entity)) return ValueKind::boolean;
    if (std::holds_alternative<BinaryExpr>(entity) || std::holds_alternative<std::int32_t>(entity))
        return ValueKind::i32;
    return ValueKind::unavailable;
}

bool Entities::equivalent(const Structure& a, const Structure& b) const {
    if (a.fields.size() != b.fields.size() || a.members.size() != b.members.size()) return false;
    for (std::size_t i = 0; i < a.fields.size(); ++i) {
        const auto& x = std::get<Region>((*this)[a.fields[i]]);
        const auto& y = std::get<Region>((*this)[b.fields[i]]);
        if (x.type != y.type || x.writable != y.writable || bool(x.initial) != bool(y.initial)) return false;
        if (x.initial && x.initial->id != y.initial->id) return false;
    }
    for (std::size_t i = 0; i < a.members.size(); ++i) {
        const auto& [label, target] = a.members[i];
        auto field = std::find(a.fields.begin(), a.fields.end(), target);
        auto mapped = field == a.fields.end() ? target : b.fields[field - a.fields.begin()];
        if (label != b.members[i].first || mapped != b.members[i].second) return false;
    }
    return true;
}

EntityId Entities::structure(Structure value) {
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (auto other = std::get_if<Structure>(&entries[i]); other && equivalent(*other, value))
            return EntityId{i};
    return add(std::move(value));
}
}
