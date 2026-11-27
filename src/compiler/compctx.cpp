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
        entry->second = add(Literal{value});
    return entry->second;
}

bool Compctx::is_type(CompentRef id) const {
    const auto& type = (*this)[id];
    return std::holds_alternative<Basetype>(type) || id == unit ||
           std::holds_alternative<Struct>(type) || std::holds_alternative<Tuple>(type) ||
           std::holds_alternative<Array>(type) || std::holds_alternative<Type>(type) ||
           std::holds_alternative<FnType>(type);
}

ValueType Compctx::value_type_of(CompentRef id) const {
    if (id == unit)
        return ValueType::unit;
    if (auto base = std::get_if<Basetype>(&(*this)[id]))
        return base->type;
    return ValueType::unavailable;
}

std::optional<CompentRef> Compctx::type_of_value(CompentRef id) const {
    const auto& compent = (*this)[id];
    if (auto expr = std::get_if<Expr>(&compent))
        return expr->type;
    if (auto literal = std::get_if<Literal>(&compent))
        return std::holds_alternative<bool>(literal->value) ? bool_type : i32_type;
    if (auto scope = std::get_if<Scope>(&compent)) {
        if (scope->body.tail)
            return type_of_value(scope->body.tail->id);
        return unit;
    }
    if (std::holds_alternative<Unit>(compent))
        return unit;
    if (auto region = std::get_if<Region>(&compent); region && region->type != unit)
        return region->type;
    return {};
}

ValueType Compctx::value_type(CompentRef id) const {
    auto type = type_of_value(id);
    return type ? value_type_of(*type) : ValueType::unavailable;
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
