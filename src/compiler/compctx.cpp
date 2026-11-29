#include "compctx.hpp"
#include "base/arithmetic.hpp"
#include <algorithm>

namespace islang {
Compctx::Compctx() {
    for (auto type : numeric_types)
        if (!basetypes.contains(type))
            basetypes.emplace(type, add(Basetype{type}));
}

CompentRef Compctx::add(Compent value) {
    auto id = CompentRef{compents.size()};
    compents.push_back(std::move(value));
    return id;
}

CompentRef Compctx::intern_literal(Scalar value) {
    auto [entry, fresh] = literals.try_emplace(value);
    if (fresh)
        entry->second = add(Literal{value});
    return entry->second;
}

CompentRef Compctx::field_place(CompentRef base, CompentRef field) {
    auto [entry, fresh] = field_places.try_emplace({base, field});
    if (fresh)
        entry->second = add(FieldPlace{base, field});
    return entry->second;
}

const Region* Compctx::region_of(CompentRef id) const {
    if (auto place = std::get_if<FieldPlace>(&(*this)[id]))
        id = place->field;
    return std::get_if<Region>(&(*this)[id]);
}

bool Compctx::writable(CompentRef id) const {
    if (auto index = std::get_if<ArrayIndex>(&(*this)[id]))
        return writable(index->base.id);
    if (auto place = std::get_if<FieldPlace>(&(*this)[id]))
        return writable(place->base);
    auto region = region_of(id);
    return region && region->access == RegionAccess::writable;
}

std::optional<CompentRef> Compctx::storage_root(CompentRef id) const {
    while (auto index = std::get_if<ArrayIndex>(&(*this)[id]))
        id = index->base.id;
    return region_of(id) ? std::optional{id} : std::nullopt;
}

bool Compctx::is_type(CompentRef id) const {
    const auto& type = (*this)[id];
    return std::holds_alternative<Basetype>(type) || id == unit ||
           std::holds_alternative<Enum>(type) || std::holds_alternative<Union>(type) ||
           std::holds_alternative<Struct>(type) || std::holds_alternative<Tuple>(type) ||
           std::holds_alternative<Array>(type) || std::holds_alternative<Type>(type) ||
           std::holds_alternative<FnType>(type);
}

std::optional<std::int64_t> Compctx::integer_value(CompentRef id) const {
    const auto* literal = std::get_if<Literal>(&(*this)[id]);
    if (!literal)
        return {};
    if (const auto* number = std::get_if<Number>(&literal->value))
        return islang::integer_value(*number);
    return {};
}

ValueType Compctx::value_type_of(CompentRef id) const {
    if (id == unit)
        return ValueType::unit;
    if (auto base = std::get_if<Basetype>(&(*this)[id]))
        return base->type;
    if (auto array = std::get_if<Array>(&(*this)[id])) {
        auto element = array->element;
        while (auto nested = std::get_if<Array>(&(*this)[element]))
            element = nested->element;
        return is_scalar(value_type_of(element)) ? ValueType::array : ValueType::unavailable;
    }
    return ValueType::unavailable;
}

std::optional<CompentRef> Compctx::type_of_value(CompentRef id) const {
    const auto& compent = (*this)[id];
    if (auto expr = std::get_if<Expr>(&compent))
        return expr->type;
    if (auto init = std::get_if<ArrayInit>(&compent))
        return init->type;
    if (auto index = std::get_if<ArrayIndex>(&compent))
        return index->type;
    if (auto literal = std::get_if<Literal>(&compent)) {
        if (std::holds_alternative<std::string>(literal->value))
            return str_type;
        if (std::holds_alternative<bool>(literal->value))
            return bool_type;
        return basetype(std::get<Number>(literal->value).type);
    }
    if (auto scope = std::get_if<Scope>(&compent))
        return scope->body.result;
    if (std::holds_alternative<Unit>(compent))
        return unit;
    if (auto region = region_of(id); region && region->type != unit)
        return region->type;
    return {};
}

ValueType Compctx::value_type(CompentRef id) const {
    auto type = type_of_value(id);
    return type ? value_type_of(*type) : ValueType::unavailable;
}

bool Compctx::equivalent_regions(const std::vector<CompentRef>& left_regions,
                                 const Bindings&                left_names,
                                 const std::vector<CompentRef>& right_regions,
                                 const Bindings&                right_names) const {
    if (left_regions.size() != right_regions.size() || left_names.size() != right_names.size())
        return false;

    for (std::size_t i = 0; i < left_regions.size(); ++i) {
        const auto& lhs = std::get<Region>((*this)[left_regions[i]]);
        const auto& rhs = std::get<Region>((*this)[right_regions[i]]);

        if (lhs.type != rhs.type || lhs.access != rhs.access)
            return false;
        if (lhs.initial.has_value() != rhs.initial.has_value())
            return false;
        if (lhs.initial && lhs.initial->id != rhs.initial->id)
            return false;
    }

    for (std::size_t i = 0; i < left_names.size(); ++i) {
        const auto& left = left_names[i];
        const auto& right = right_names[i];
        if (left.name != right.name)
            return false;

        // Internal aliases correspond by field position. External references retain their identity.
        auto expected = left.target;
        auto field    = std::find(left_regions.begin(), left_regions.end(), left.target);
        if (field != left_regions.end())
            expected = right_regions[field - left_regions.begin()];
        if (expected != right.target)
            return false;
    }
    return true;
}

CompentRef Compctx::intern_struct(Struct value) {
    auto regions = value.fields;
    regions.insert(regions.end(), value.static_regions.begin(), value.static_regions.end());
    for (std::size_t i = 0; i < compents.size(); ++i) {
        auto other = std::get_if<Struct>(&compents[i]);
        if (!other || other->fields.size() != value.fields.size() ||
            other->static_regions.size() != value.static_regions.size())
            continue;
        auto other_regions = other->fields;
        other_regions.insert(other_regions.end(), other->static_regions.begin(),
                             other->static_regions.end());
        if (equivalent_regions(other_regions, other->members, regions, value.members))
            return CompentRef{i};
    }
    return add(std::move(value));
}

CompentRef Compctx::intern_union(Union value) {
    for (std::size_t i = 0; i < compents.size(); ++i) {
        auto other = std::get_if<Union>(&compents[i]);
        if (other &&
            equivalent_regions(other->regions, other->members, value.regions, value.members))
            return CompentRef{i};
    }
    return add(std::move(value));
}

CompentRef Compctx::intern_enum(const Bindings& payloads) {
    for (std::size_t i = 0; i < compents.size(); ++i) {
        auto other = std::get_if<Enum>(&compents[i]);
        if (!other || other->variants.size() != payloads.size())
            continue;

        if (std::equal(payloads.begin(), payloads.end(), other->variants.begin(),
                       [this](const auto& declared, const auto& interned) {
                           const auto& variant = std::get<EnumVariant>((*this)[interned.target]);
                           return declared.name == interned.name &&
                                  declared.target == variant.payload;
                       }))
            return CompentRef{i};
    }

    // Create variants only after deciding that the enclosing enum has a new identity.
    auto     owner = add(Enum{});
    Bindings variants;
    for (const auto& binding : payloads) {
        auto variant = add(EnumVariant{owner, variants.size(), binding.target});
        variants.emplace_back(binding.name, variant, binding.declaration);
    }
    std::get<Enum>(compents[static_cast<std::size_t>(owner)]).variants = std::move(variants);
    return owner;
}
} // namespace islang
