#include "compctx.hpp"
#include <algorithm>

namespace islang {
CompentRef Compctx::add(Compent value) {
    auto id = CompentRef{compents.size()};
    compents.push_back(std::move(value));
    return id;
}

CompentRef Compctx::integer(std::int32_t value) {
    auto [entry, fresh] = integers.try_emplace(value);
    if (fresh)
        entry->second = add(value);
    return entry->second;
}

bool Compctx::is_type(CompentRef id) const {
    const auto& type = (*this)[id];
    return id == i32_type || id == bool_type || id == unit ||
           std::holds_alternative<Struct>(type) || std::holds_alternative<TupleType>(type) ||
           std::holds_alternative<ArrayType>(type) || std::holds_alternative<NominalType>(type) ||
           std::holds_alternative<FnType>(type);
}

ValueType Compctx::value_type_of(CompentRef id) {
    if (id == i32_type)
        return ValueType::i32;
    if (id == bool_type)
        return ValueType::boolean;
    if (id == unit)
        return ValueType::unit;
    return ValueType::unavailable;
}

ValueType Compctx::value_type(CompentRef id) const {
    const auto& entity = (*this)[id];
    if (auto call = std::get_if<FnCall>(&entity)) {
        auto signature = std::get<Fn>((*this)[call->function]).signature;
        auto result    = std::get<FnType>((*this)[signature]).result;
        return value_type_of(result);
    }
    if (auto scope = std::get_if<Scope>(&entity))
        return scope->body.tail ? value_type(scope->body.tail->id) : ValueType::unit;
    if (std::holds_alternative<Unit>(entity))
        return ValueType::unit;
    if (auto region = std::get_if<Region>(&entity)) {
        auto kind = value_type_of(region->type);
        return kind == ValueType::unit ? ValueType::unavailable : kind;
    }
    if (auto read = std::get_if<Read>(&entity))
        return value_type(read->region);
    if (auto branch = std::get_if<Conditional>(&entity))
        return value_type(branch->consequent.id);
    if (std::holds_alternative<bool>(entity) || std::holds_alternative<Comparison>(entity))
        return ValueType::boolean;
    if (std::holds_alternative<BinaryExpr>(entity) || std::holds_alternative<std::int32_t>(entity))
        return ValueType::i32;
    return ValueType::unavailable;
}

bool Compctx::equivalent(const Struct& left, const Struct& right) const {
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

CompentRef Compctx::intern_struct(Struct value) {
    for (std::size_t i = 0; i < compents.size(); ++i)
        if (auto other = std::get_if<Struct>(&compents[i]); other && equivalent(*other, value))
            return CompentRef{i};
    return add(std::move(value));
}
} // namespace islang
