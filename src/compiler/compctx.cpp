#include "compctx.hpp"
#include "base/arithmetic.hpp"
#include <algorithm>

namespace islang {
namespace {
std::string_view value_name(ValueType type) {
    switch (type) {
        case ValueType::i32:         return "i32";
        case ValueType::i64:         return "i64";
        case ValueType::boolean:     return "bool";
        case ValueType::str:         return "str";
        case ValueType::array:       return "";
        case ValueType::unit:        return "()";
        case ValueType::never:       return "never";
        case ValueType::unavailable: return "";
        default:                     return number_name(type);
    }
    return "";
}

} // namespace

std::string Compctx::describe_type(CompentRef id, std::span<const std::string_view> aliases,
                                  unsigned depth) const {
    auto describe = [&](CompentRef part) { return describe_type(part, aliases, depth + 1); };
    auto list = [&](const auto& parts) {
        std::string result;
        for (auto part : parts) {
            if (!result.empty())
                result += ", ";
            result += describe(part);
        }
        return result;
    };
    auto label = [](std::string_view kind, CompentRef ref) {
        return std::string(kind) + " #" + std::to_string(static_cast<std::size_t>(ref));
    };
    auto alias = [&](CompentRef ref) {
        const auto i = static_cast<std::size_t>(ref);
        return i < aliases.size() ? aliases[i] : std::string_view{};
    };
    const auto& compent = (*this)[id];
    if (auto name = value_name(value_type_of(id)); !name.empty())
        return std::string(name);
    if (auto name = alias(id); !name.empty() && !std::holds_alternative<FnType>(compent))
        return std::string(name);
    if (depth >= 6)
        return label("type", id);
    if (std::holds_alternative<Struct>(compent))
        return label("struct", id);
    if (std::holds_alternative<Enum>(compent))
        return label("enum", id);
    if (std::holds_alternative<Union>(compent))
        return label("union", id);
    if (auto sum = std::get_if<Sum>(&compent)) {
        std::string alternatives;
        for (auto variant : sum->variants) {
            if (!alternatives.empty())
                alternatives += " | ";
            alternatives += describe(std::get<EnumVariant>((*this)[variant]).payload);
        }
        return '(' + alternatives + ')';
    }
    if (auto pointer = std::get_if<Pointer>(&compent))
        return describe(pointer->target) + '*';
    if (auto slice = std::get_if<Slice>(&compent))
        return describe(slice->element) + "[]";
    if (auto array = std::get_if<Array>(&compent)) {
        std::string dimensions;
        auto element = id;
        do {
            dimensions += '[' + std::to_string(array->extent) + ']';
            element = array->element;
            array = std::get_if<Array>(&(*this)[element]);
        } while (array && alias(element).empty());
        return describe(element) + dimensions;
    }
    if (auto tuple = std::get_if<Tuple>(&compent))
        return '(' + list(tuple->parts) + (tuple->parts.size() == 1 ? ",)" : ")");
    if (auto fn = std::get_if<FnType>(&compent)) {
        auto parameters = list(fn->parameters);
        if (fn->tail == parser::ParameterTail::repeat)
            parameters += " ...";
        if (fn->tail == parser::ParameterTail::rest)
            parameters += parameters.empty() ? "..." : ", ...";
        return "fn(" + parameters + "):" + describe(fn->result);
    }
    return label("type", id);
}

std::string Compctx::describe_compent(CompentRef id) const {
    if (is_type(id))
        return "type " + describe_type(id);
    if (const auto* name = std::get_if<Name>(&(*this)[id]))
        return "name '@" + name->spelling + "'";
    if (auto kind = compent_kind(id, *this))
        return std::string(kind_spelling(*kind));
    return "compent";
}

Compctx::Compctx() {
    for (auto type : numeric_types)
        if (!basetypes.contains(type))
            basetypes.emplace(type, add(Basetype{type}));
}

CompentRef Compctx::add(Compent value) {
    auto id = CompentRef{compents.size()};
    if (region_observers && std::holds_alternative<Region>(value))
        created_regions.push_back(id);
    compents.push_back(std::move(value));
    return id;
}

Compctx::RegionCreations::RegionCreations(Compctx& ctx)
    : ctx(ctx), begin(ctx.created_regions.size()) {
    ++ctx.region_observers;
}

Compctx::RegionCreations::~RegionCreations() {
    // An outer construction can adopt a region delivered by a nested one.
    if (--ctx.region_observers == 0)
        ctx.created_regions.clear();
}

bool Compctx::RegionCreations::contains(CompentRef region) const {
    return std::ranges::binary_search(std::span{ctx.created_regions}.subspan(begin), region);
}

CompentRef Compctx::register_kind(Kind kind, Pattern pattern) {
    pattern.category = kind;
    auto id = add(std::move(pattern));
    kind_patterns[static_cast<std::size_t>(kind)] = id;
    return id;
}

CompentRef Compctx::intern_literal(Scalar value) {
    auto [entry, fresh] = literals.try_emplace(value);
    if (fresh)
        entry->second = add(Literal{value});
    return entry->second;
}

CompentRef Compctx::intern_constant(CompentRef type, std::vector<CompentRef> parts, Compent value) {
    auto [entry, fresh] = constants.try_emplace(std::pair{type, std::move(parts)});
    if (fresh) {
        entry->second = add(std::move(value));
        // Evaluated composites retain the same payload shape as pending constructors.
        composite_literals.insert(entry->second);
    }
    return entry->second;
}

bool Compctx::is_literal(CompentRef id) const {
    return id == unit || std::holds_alternative<Literal>((*this)[id]) ||
           composite_literals.contains(id);
}

CompentRef Compctx::intern_name(std::string spelling, std::optional<CompentRef> target) {
    auto [entry, fresh] = retained_names.try_emplace({std::move(spelling), target});
    if (fresh)
        entry->second = add(Name{entry->first.first, target});
    return entry->second;
}

CompentRef Compctx::field_place(CompentRef base, CompentRef field) {
    auto [entry, fresh] = field_places.try_emplace({base, field});
    if (fresh)
        entry->second = add(FieldPlace{base, field});
    return entry->second;
}

std::optional<CompentRef> Compctx::find_field_place(CompentRef base, CompentRef field) const {
    auto found = field_places.find({base, field});
    if (found == field_places.end())
        return {};
    return found->second;
}

std::size_t Compctx::field_position(const FieldPlace& place) const {
    const auto& fields = std::get<Struct>((*this)[*type_of_value(place.base)]).fields;
    return std::find(fields.begin(), fields.end(), place.field) - fields.begin();
}

const Region* Compctx::region_of(CompentRef id) const {
    if (auto place = std::get_if<FieldPlace>(&(*this)[id]))
        id = place->field;
    return std::get_if<Region>(&(*this)[id]);
}

std::optional<EntRef> Compctx::implicit_initializer(CompentRef type, Span span) const {
    const auto found = implicit_initializers.find(type);
    if (found == implicit_initializers.end())
        return {};
    return EntRef{found->second, span};
}

std::optional<EntRef> Compctx::field_initializer(CompentRef field, std::span<const EntRef> arguments,
                                                std::size_t position, Span span,
                                                bool use_defaults) const {
    if (position < arguments.size())
        return arguments[position];
    if (!use_defaults)
        return {};
    const auto& region = *region_of(field);
    return region.initial ? region.initial : implicit_initializer(region.type, span);
}

std::optional<PlaceInfo> Compctx::place_of(CompentRef id) const {
    for (;;) {
        const auto& entity = (*this)[id];
        if (const auto* index = std::get_if<ArrayIndex>(&entity)) {
            auto type = type_of_value(index->base.id);
            if (!type || std::holds_alternative<Slice>((*this)[*type]))
                return {};
            id = index->base.id;
        } else if (const auto* field = std::get_if<FieldPlace>(&entity)) {
            id = field->base;
        } else if (const auto* member = std::get_if<UnionMember>(&entity)) {
            id = member->base.id;
        } else if (const auto* region = std::get_if<Region>(&entity)) {
            auto access = region->access == RegionAccess::writable ? PlaceAccess::writable
                                                                  : PlaceAccess::immutable;
            return PlaceInfo{id, access};
        } else if (std::holds_alternative<Dereference>(entity)) {
            return PlaceInfo{id, PlaceAccess::pointer};
        } else {
            return {};
        }
    }
}

std::optional<PlaceProjection> Compctx::place_projection(EntRef target) const {
    const auto& entity = (*this)[target.id];
    if (const auto* index = std::get_if<ArrayIndex>(&entity))
        return PlaceProjection{index->base, {index->index, {}}};
    if (const auto* field = std::get_if<FieldPlace>(&entity))
        return PlaceProjection{{field->base, target.span}, {target, field_position(*field)}};
    return {};
}

bool Compctx::writable(CompentRef id) const {
    const auto place = place_of(id);
    return place && place->may_write();
}

bool Compctx::is_type(CompentRef id) const {
    const auto& type = (*this)[id];
    return std::holds_alternative<Basetype>(type) || id == unit ||
           std::holds_alternative<Enum>(type) || std::holds_alternative<Sum>(type) ||
           std::holds_alternative<Union>(type) ||
           std::holds_alternative<Struct>(type) || std::holds_alternative<Tuple>(type) ||
           std::holds_alternative<Array>(type) || std::holds_alternative<Type>(type) ||
           std::holds_alternative<Slice>(type) || std::holds_alternative<Pointer>(type) ||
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
    if (std::holds_alternative<FnType>((*this)[id]))
        return ValueType::fn;
    if (id == unit)
        return ValueType::unit;
    if (auto base = std::get_if<Basetype>(&(*this)[id]))
        return base->type;
    if (auto array = std::get_if<Array>(&(*this)[id])) {
        auto element = array->element;
        while (auto nested = std::get_if<Array>(&(*this)[element]))
            element = nested->element;
        return is_stored_value(value_type_of(element)) ? ValueType::array : ValueType::unavailable;
    }
    if (auto slice = std::get_if<Slice>(&(*this)[id]))
        return is_stored_value(value_type_of(slice->element)) ? ValueType::slice : ValueType::unavailable;
    if (std::holds_alternative<Pointer>((*this)[id]))
        return ValueType::pointer;
    if (auto choice = std::get_if<Union>(&(*this)[id])) {
        if (std::ranges::all_of(choice->regions, [this](auto member) {
                return representation_bytes(value_type_of(region_of(member)->type)) != 0;
            }))
            return ValueType::union_;
    }
    auto stored_variant = [this](CompentRef alternative) {
        auto payload = std::get<EnumVariant>((*this)[alternative]).payload;
        return payload == unit || is_stored_value(value_type_of(payload));
    };
    if (auto enumeration = std::get_if<Enum>(&(*this)[id]); enumeration &&
        std::ranges::all_of(enumeration->variants, stored_variant, &Binding::target))
        return ValueType::product;
    if (auto sum = std::get_if<Sum>(&(*this)[id]); sum &&
        std::ranges::all_of(sum->variants, stored_variant))
        return ValueType::product;
    if (auto tuple = std::get_if<Tuple>(&(*this)[id])) {
        if (std::ranges::all_of(tuple->parts, [this](auto part) {
                return part == unit || is_stored_value(value_type_of(part));
            }))
            return ValueType::product;
    }
    if (auto structure = std::get_if<Struct>(&(*this)[id])) {
        if (std::ranges::all_of(structure->fields, [this](auto field) {
                return is_stored_value(value_type_of(region_of(field)->type));
            }))
            return ValueType::product;
    }
    return ValueType::unavailable;
}

void Compctx::set_fn_signature(CompentRef id, CompentRef signature) {
    std::get<Fn>(compents[static_cast<std::size_t>(id)]).signature = signature;
}

std::optional<CompentRef> Compctx::type_of_value(CompentRef id) const {
    const auto& compent = (*this)[id];
    if (auto fn = std::get_if<Fn>(&compent))
        return fn->signature;
    if (auto expr = std::get_if<Expr>(&compent))
        return expr->type;
    if (auto init = std::get_if<UnionInit>(&compent))
        return init->type;
    if (auto member = std::get_if<UnionMember>(&compent))
        return region_of(member->member)->type;
    if (auto init = std::get_if<EnumInit>(&compent))
        return std::get<EnumVariant>((*this)[init->variant]).owner;
    if (auto init = std::get_if<TupleInit>(&compent))
        return init->type;
    if (auto init = std::get_if<InstanceInit>(&compent))
        return init->type;
    if (auto init = std::get_if<StructInit>(&compent))
        return init->type;
    if (auto init = std::get_if<ArrayInit>(&compent))
        return init->type;
    if (auto index = std::get_if<ArrayIndex>(&compent))
        return index->type;
    if (auto place = std::get_if<Dereference>(&compent))
        return place->type;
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
        auto lhs = left.target;
        auto rhs = right.target;
        while (const auto* selection = std::get_if<FieldPlace>(&(*this)[lhs])) {
            const auto* other = std::get_if<FieldPlace>(&(*this)[rhs]);
            if (!other || selection->field != other->field)
                break;
            lhs = selection->base;
            rhs = other->base;
        }
        auto field = std::ranges::find(left_regions, lhs);
        if (field != left_regions.end())
            lhs = right_regions[field - left_regions.begin()];
        if (lhs != rhs)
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
    const auto defaultable = std::ranges::all_of(value.fields, [&](CompentRef field) {
        const auto& region = *region_of(field);
        return region.initial || implicit_initializers.contains(region.type);
    });
    const auto type = add(std::move(value));
    if (defaultable)
        implicit_initializers.emplace(type, add(StructInit{type, {}}));
    return type;
}

CompentRef Compctx::intern_union(Union value) {
    for (std::size_t i = 0; i < compents.size(); ++i) {
        auto other = std::get_if<Union>(&compents[i]);
        if (other &&
            equivalent_regions(other->regions, other->members, value.regions, value.members))
            return CompentRef{i};
    }
    const auto type = add(std::move(value));
    if (value_type_of(type) == ValueType::union_)
        implicit_initializers.emplace(type, add(UnionInit{type, {}}));
    return type;
}

CompentRef Compctx::intern_enum(const std::vector<CompentRef>& regions, const Bindings& members) {
    const auto position = [&](CompentRef region) {
        return static_cast<std::size_t>(std::ranges::find(regions, region) - regions.begin());
    };
    for (std::size_t i = 0; i < compents.size(); ++i) {
        const auto* other = std::get_if<Enum>(&compents[i]);
        if (!other || other->variants.size() != regions.size() ||
            other->members.size() != members.size())
            continue;
        if (std::equal(members.begin(), members.end(), other->members.begin(),
                       [&](const auto& declared, const auto& interned) {
            const auto& variant = std::get<EnumVariant>((*this)[interned.target]);
            const auto* region = region_of(declared.target);
            return declared.name == interned.name && position(declared.target) == variant.index &&
                   region->type == variant.payload && region->access == region_of(*variant.region)->access;
        }))
            return CompentRef{i};
    }

    const auto owner = add(Enum{});
    Enum value;
    for (const auto& member : members) {
        const auto index = position(member.target);
        if (index == value.variants.size()) {
            const auto payload = region_of(member.target)->type;
            const auto variant = add(EnumVariant{owner, index, payload, member.target});
            value.variants.emplace_back(member.name, variant, member.declaration);
        }
        value.members.emplace_back(member.name, value.variants[index].target, member.declaration);
    }
    std::get<Enum>(compents[static_cast<std::size_t>(owner)]) = std::move(value);
    return owner;
}

CompentRef Compctx::intern_sum(std::span<const CompentRef> types) {
    std::vector<CompentRef> alternatives;
    for (auto type : types) {
        if (auto sum = std::get_if<Sum>(&(*this)[type])) {
            for (auto alternative : sum->variants)
                alternatives.push_back(std::get<EnumVariant>((*this)[alternative]).payload);
        } else {
            alternatives.push_back(type);
        }
    }
    std::ranges::sort(alternatives);
    alternatives.erase(std::unique(alternatives.begin(), alternatives.end()), alternatives.end());
    if (alternatives.size() == 1)
        return alternatives.front();
    auto [entry, fresh] = sum_types.try_emplace(alternatives);
    if (fresh) {
        auto owner = add(Sum{});
        Sum sum;
        for (auto payload : alternatives)
            sum.variants.push_back(add(EnumVariant{owner, sum.variants.size(), payload}));
        std::get<Sum>(compents[static_cast<std::size_t>(owner)]) = std::move(sum);
        entry->second = owner;
    }
    return entry->second;
}

std::optional<CompentRef> Compctx::sum_variant(CompentRef owner, CompentRef payload) const {
    if (const auto* sum = std::get_if<Sum>(&(*this)[owner])) {
        auto found = std::ranges::find_if(sum->variants, [&](auto ref) {
            return std::get<EnumVariant>((*this)[ref]).payload == payload;
        });
        if (found != sum->variants.end())
            return *found;
    }
    return {};
}
} // namespace islang
