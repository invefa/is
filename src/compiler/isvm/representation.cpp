#include "representation.hpp"
#include "compiler/compctx.hpp"
#include <algorithm>

namespace islang::isvm {
ValueType type_representation(CompentRef id, const Compctx& ctx) {
    const auto& type = ctx[id];
    if (std::holds_alternative<FnType>(type))
        return ValueType::fn;
    if (id == Compctx::unit)
        return ValueType::unit;
    if (const auto* base = std::get_if<Basetype>(&type))
        return base->type;
    if (const auto* array = std::get_if<Array>(&type)) {
        auto element = array->element;
        while (const auto* nested = std::get_if<Array>(&ctx[element]))
            element = nested->element;
        return is_stored_value(type_representation(element, ctx)) ? ValueType::array : ValueType::unavailable;
    }
    if (const auto* slice = std::get_if<Slice>(&type))
        return is_stored_value(type_representation(slice->element, ctx)) ? ValueType::slice : ValueType::unavailable;
    if (std::holds_alternative<Pointer>(type))
        return ValueType::pointer;
    if (const auto* choice = std::get_if<Union>(&type)) {
        if (std::ranges::all_of(choice->regions, [&](auto member) {
                return representation_bytes(type_representation(ctx.region_of(member)->type, ctx)) != 0;
            }))
            return ValueType::union_;
    }
    auto stored_part = [&](CompentRef part) {
        return part == Compctx::unit || is_stored_value(type_representation(part, ctx));
    };
    auto stored_variant = [&](CompentRef alternative) {
        return stored_part(std::get<EnumVariant>(ctx[alternative]).payload);
    };
    if (const auto* enumeration = std::get_if<Enum>(&type); enumeration &&
        std::ranges::all_of(enumeration->variants, stored_variant, &Binding::target))
        return ValueType::product;
    if (const auto* sum = std::get_if<Sum>(&type); sum &&
        std::ranges::all_of(sum->variants, stored_variant))
        return ValueType::product;
    if (const auto* tuple = std::get_if<Tuple>(&type); tuple &&
        std::ranges::all_of(tuple->parts, stored_part))
        return ValueType::product;
    if (const auto* structure = std::get_if<Struct>(&type)) {
        if (std::ranges::all_of(structure->fields, [&](auto field) {
                return is_stored_value(type_representation(ctx.region_of(field)->type, ctx));
            }))
            return ValueType::product;
    }
    return ValueType::unavailable;
}

ValueType value_representation(CompentRef value, const Compctx& ctx) {
    const auto type = ctx.type_of_value(value);
    return type ? type_representation(*type, ctx) : ValueType::unavailable;
}
} // namespace islang::isvm
