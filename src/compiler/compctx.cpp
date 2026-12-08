#include "compctx.hpp"
#include "base/arithmetic.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>

namespace islang {
namespace {
std::string_view value_name(ValueType type) {
    switch (type) {
        case ValueType::i32:         return "i32";
        case ValueType::i64:         return "i64";
        case ValueType::boolean:     return "bool";
        case ValueType::character:   return "char";
        case ValueType::str:         return "str";
        case ValueType::array:       return "";
        case ValueType::unit:        return "()";
        case ValueType::never:       return "()!";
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
            auto spelling = describe(part);
            result += part == never_type ? "(" + spelling + ")" : spelling;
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
    if (id == unit)
        return "()";
    if (auto name = value_name(basetype_kind(id)); !name.empty())
        return std::string(name);
    if (auto name = alias(id); !name.empty() && !has_type<FnType>(compent))
        return std::string(name);
    if (depth >= 6)
        return label("type", id);
    if (has_type<Struct>(compent))
        return label("struct", id);
    if (has_type<Enum>(compent))
        return label("enum", id);
    if (has_type<Union>(compent))
        return label("union", id);
    if (auto sum = type_if<SumType>(&compent)) {
        std::string alternatives;
        for (auto variant : sum->variants) {
            if (!alternatives.empty())
                alternatives += " | ";
            alternatives += describe(std::get<EnumVariant>((*this)[variant]).payload);
        }
        return '(' + alternatives + ')';
    }
    if (auto pointer = type_if<Pointer>(&compent)) {
        auto target = describe(pointer->target);
        if (!pointer->writable)
            return target + '*';
        if (has_type<Pointer>((*this)[pointer->target]) && target.ends_with('*')) {
            target.insert(target.size() - 1, " mut");
            return target + '*';
        }
        if (has_type<FnType>((*this)[pointer->target]) || target.find('*') != std::string::npos)
            target = '(' + target + ')';
        return "mut " + target + '*';
    }
    if (auto slice = type_if<Slice>(&compent))
        return describe(slice->element) + "[]";
    if (auto array = type_if<Array>(&compent)) {
        std::string dimensions;
        auto element = id;
        do {
            dimensions += '[' + (array->index_enum ? describe(*array->index_enum)
                                                   : std::to_string(array->extent)) + ']';
            element = array->element;
            array = type_if<Array>(&(*this)[element]);
        } while (array && alias(element).empty());
        return describe(element) + dimensions;
    }
    if (auto tuple = type_if<Tuple>(&compent))
        return '(' + list(tuple->parts) + (tuple->parts.size() == 1 ? ",)" : ")");
    if (auto fn = type_if<FnType>(&compent)) {
        std::string parameters;
        for (std::size_t i = 0; i < fn->parameters.size(); ++i) {
            if (i)
                parameters += ", ";
            parameters += describe(fn->parameters[i]);
            if (fn->repeated == i)
                parameters += " ...";
        }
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
    basetypes.emplace(ValueType::character, add(BaseType{ValueType::character}));
    for (auto type : numeric_types)
        if (!basetypes.contains(type))
            basetypes.emplace(type, add(BaseType{type}));
}

CompentRef Compctx::add(Compent value) {
    auto id = CompentRef{compents.size()};
    if (auto* pattern = std::get_if<Patt>(&value))
        pattern->identity = patterns.try_emplace(patt_key(*pattern, *this), patterns.size()).first->second;
    if (region_observers && std::holds_alternative<Region>(value))
        created_regions.push_back(id);
    compents.push_back(std::move(value));
    return id;
}

bool Compctx::capture_visible(CompentRef id, Span use) const {
    auto visible = [&](auto&& self, CompentRef ref, std::set<CompentRef>& seen) -> bool {
        if (!seen.insert(ref).second)
            return true;
        auto owner = private_entities.find(ref);
        if (owner != private_entities.end() && !public_entities.contains(ref) &&
            (use.begin < owner->second.begin || owner->second.end < use.end))
            return false;
        const auto& entity = (*this)[ref];
        if (const auto* name = std::get_if<Name>(&entity))
            return !name->target || self(self, *name->target, seen);
        if (const auto* pack = std::get_if<Pack>(&entity)) {
            for (auto part : pack->parts)
                if (!self(self, part, seen))
                    return false;
            for (const auto& member : pack->members)
                if (!self(self, member.target, seen))
                    return false;
        }
        if (const auto* field = std::get_if<FieldPlace>(&entity))
            return self(self, field->base, seen) && self(self, field->field, seen);
        if (const auto* index = std::get_if<ArrayIndex>(&entity))
            return self(self, index->base.id, seen);
        if (const auto* member = std::get_if<UnionMember>(&entity))
            return self(self, member->base.id, seen);
        if (const auto* expr = std::get_if<Expr>(&entity))
            if (const auto* read = std::get_if<Read>(&expr->as))
                return self(self, read->region, seen);
        return true;
    };
    std::set<CompentRef> seen;
    return visible(visible, id, seen);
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

CompentRef Compctx::register_kind(Kind kind, Patt pattern) {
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
    const auto& fields = type_as<Struct>((*this)[*type_of_value(place.base)]).fields;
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
            if (!type || has_type<Slice>((*this)[*type]))
                return {};
            id = index->base.id;
        } else if (const auto* field = std::get_if<FieldPlace>(&entity)) {
            id = field->base;
        } else if (const auto* member = std::get_if<UnionMember>(&entity)) {
            id = member->base.id;
        } else if (const auto* region = std::get_if<Region>(&entity)) {
            if (region->access == RegionAccess::inherited)
                return {};
            auto access = region->access == RegionAccess::writable ? PlaceAccess::writable
                                                                  : PlaceAccess::immutable;
            return PlaceInfo{id, access};
        } else if (const auto* dereference = std::get_if<Dereference>(&entity)) {
            const auto& pointer = type_as<Pointer>((*this)[*type_of_value(dereference->pointer.id)]);
            return PlaceInfo{id, pointer.writable ? PlaceAccess::writable : PlaceAccess::immutable};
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
    return std::holds_alternative<Type>((*this)[id]);
}

std::optional<std::int64_t> Compctx::integer_value(CompentRef id) const {
    const auto* literal = std::get_if<Literal>(&(*this)[id]);
    if (!literal)
        return {};
    if (const auto* number = std::get_if<Number>(&literal->value))
        return islang::integer_value(*number);
    return {};
}

ValueType Compctx::basetype_kind(CompentRef id) const {
    const auto* base = type_if<BaseType>(&(*this)[id]);
    return base ? base->type : ValueType::unavailable;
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
        return scope->captured ? std::nullopt : std::optional{scope->body.result};
    if (has_type<Unit>(compent))
        return unit;
    if (auto region = region_of(id); region && region->type != unit)
        return region->type;
    return {};
}

ValueType Compctx::value_basetype(CompentRef id) const {
    auto type = type_of_value(id);
    return type ? basetype_kind(*type) : ValueType::unavailable;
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
        if (left.name != right.name || left.private_module != right.private_module)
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

CompentRef Compctx::intern_pack(Pack value) {
    const bool empty = value == Pack{};
    if (empty && empty_pack)
        return *empty_pack;
    for (std::size_t i = 0; i < compents.size(); ++i) {
        if (const auto* prior = std::get_if<Pack>(&compents[i]); prior && *prior == value) {
            if (empty)
                empty_pack = CompentRef{i};
            return CompentRef{i};
        }
    }
    const auto id = add(std::move(value));
    if (empty)
        empty_pack = id;
    return id;
}

CompentRef Compctx::intern_struct(Struct value) {
    auto regions = value.fields;
    regions.insert(regions.end(), value.static_regions.begin(), value.static_regions.end());
    for (std::size_t i = 0; i < compents.size(); ++i) {
        auto other = type_if<Struct>(&compents[i]);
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
        auto other = type_if<Union>(&compents[i]);
        if (other &&
            equivalent_regions(other->regions, other->members, value.regions, value.members))
            return CompentRef{i};
    }
    const auto type = add(std::move(value));
    if (isvm::type_representation(type, *this) == ValueType::union_)
        implicit_initializers.emplace(type, add(UnionInit{type, {}}));
    return type;
}

CompentRef Compctx::intern_enum(const std::vector<CompentRef>& regions, const Bindings& members) {
    const auto position = [&](CompentRef region) {
        return static_cast<std::size_t>(std::ranges::find(regions, region) - regions.begin());
    };
    for (std::size_t i = 0; i < compents.size(); ++i) {
        const auto* other = type_if<Enum>(&compents[i]);
        if (!other || other->variants.size() != regions.size() ||
            other->members.size() != members.size())
            continue;
        if (std::equal(members.begin(), members.end(), other->members.begin(),
                       [&](const auto& declared, const auto& interned) {
            const auto& variant = std::get<EnumVariant>((*this)[interned.target]);
            const auto* region = region_of(declared.target);
            return declared.name == interned.name && declared.private_module == interned.private_module &&
                   position(declared.target) == variant.index &&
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
            auto variant_binding = member;
            variant_binding.target = variant;
            value.variants.push_back(std::move(variant_binding));
        }
        auto binding = member;
        binding.target = value.variants[index].target;
        value.members.push_back(std::move(binding));
    }
    type_as<Enum>(compents[static_cast<std::size_t>(owner)]) = std::move(value);
    return owner;
}

namespace {
class TypeOrder {
    const Compctx& ctx;

    template<class Range, class Compare>
    static std::strong_ordering sequence(const Range& lhs, const Range& rhs, Compare compare) {
        return std::lexicographical_compare_three_way(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                                                      compare);
    }

    std::strong_ordering types(const std::vector<CompentRef>& lhs,
                              const std::vector<CompentRef>& rhs) const {
        return sequence(lhs, rhs, [&](auto a, auto b) { return compare(a, b); });
    }

    std::strong_ordering fields(const std::vector<CompentRef>& lhs,
                               const std::vector<CompentRef>& rhs) const {
        return sequence(lhs, rhs, [&](auto a, auto b) {
            const auto& left = *ctx.region_of(a);
            const auto& right = *ctx.region_of(b);
            auto order = compare(left.type, right.type);
            return order != 0 ? order : left.access <=> right.access;
        });
    }

    static std::strong_ordering names(const Bindings& lhs, const Bindings& rhs) {
        return sequence(lhs, rhs, [](const auto& a, const auto& b) { return a.name <=> b.name; });
    }

    static std::size_t base_order(ValueType type) {
        const auto numeric = std::ranges::find(numeric_types, type);
        if (numeric != numeric_types.end())
            return static_cast<std::size_t>(numeric - numeric_types.begin());
        constexpr std::array non_numeric{ValueType::boolean, ValueType::character,
                                         ValueType::str, ValueType::never};
        return numeric_types.size() + static_cast<std::size_t>(
            std::ranges::find(non_numeric, type) - non_numeric.begin());
    }

public:
    explicit TypeOrder(const Compctx& context) : ctx(context) {}

    std::strong_ordering compare(CompentRef lhs, CompentRef rhs) const {
        if (lhs == rhs)
            return std::strong_ordering::equal;
        const auto& left = std::get<Type>(ctx[lhs]).as;
        const auto& right = std::get<Type>(ctx[rhs]).as;
        if (auto order = left.index() <=> right.index(); order != 0)
            return order;
        auto order = std::visit([&]<class T>(const T& a) -> std::strong_ordering {
            const auto& b = std::get<T>(right);
            if constexpr (std::is_same_v<T, BaseType>) {
                return base_order(a.type) <=> base_order(b.type);
            } else if constexpr (std::is_same_v<T, Struct>) {
                if (auto result = fields(a.fields, b.fields); result != 0)
                    return result;
                if (auto result = fields(a.static_regions, b.static_regions); result != 0)
                    return result;
                return names(a.members, b.members);
            } else if constexpr (std::is_same_v<T, Tuple>) {
                if (auto result = types(a.parts, b.parts); result != 0)
                    return result;
                return names(a.members, b.members);
            } else if constexpr (std::is_same_v<T, Array>) {
                if (auto result = compare(a.element, b.element); result != 0)
                    return result;
                if (auto result = a.index_enum.has_value() <=> b.index_enum.has_value(); result != 0)
                    return result;
                return a.index_enum ? compare(*a.index_enum, *b.index_enum) : a.extent <=> b.extent;
            } else if constexpr (std::is_same_v<T, Slice>) {
                return compare(a.element, b.element);
            } else if constexpr (std::is_same_v<T, Pointer>) {
                if (auto result = compare(a.target, b.target); result != 0)
                    return result;
                return a.writable <=> b.writable;
            } else if constexpr (std::is_same_v<T, Enum>) {
                if (auto result = names(a.members, b.members); result != 0)
                    return result;
                return sequence(a.variants, b.variants, [&](const auto& x, const auto& y) {
                    return compare(std::get<EnumVariant>(ctx[x.target]).payload,
                                   std::get<EnumVariant>(ctx[y.target]).payload);
                });
            } else if constexpr (std::is_same_v<T, Union>) {
                if (auto result = fields(a.regions, b.regions); result != 0)
                    return result;
                return names(a.members, b.members);
            } else if constexpr (std::is_same_v<T, SumType>) {
                return sequence(a.variants, b.variants, [&](auto x, auto y) {
                    return compare(std::get<EnumVariant>(ctx[x]).payload,
                                   std::get<EnumVariant>(ctx[y]).payload);
                });
            } else if constexpr (std::is_same_v<T, FnType>) {
                if (auto result = types(a.parameters, b.parameters); result != 0)
                    return result;
                if (auto result = compare(a.result, b.result); result != 0)
                    return result;
                return std::pair{a.tail, a.repeated} <=> std::pair{b.tail, b.repeated};
            } else if constexpr (std::is_same_v<T, Nominal>) {
                return compare(a.underlying, b.underlying);
            } else {
                static_assert(std::is_same_v<T, Unit>);
                return std::strong_ordering::equal;
            }
        }, left);
        // Distinct identities with equivalent ordering keys retain their construction order.
        return order != 0 ? order : lhs <=> rhs;
    }
};
} // namespace

CompentRef Compctx::intern_sum(std::span<const CompentRef> types) {
    std::vector<CompentRef> alternatives;
    for (auto type : types) {
        if (auto sum = type_if<SumType>(&(*this)[type])) {
            for (auto alternative : sum->variants)
                alternatives.push_back(std::get<EnumVariant>((*this)[alternative]).payload);
        } else {
            alternatives.push_back(type);
        }
    }
    const TypeOrder order(*this);
    std::ranges::sort(alternatives, [&](auto lhs, auto rhs) { return order.compare(lhs, rhs) < 0; });
    alternatives.erase(std::unique(alternatives.begin(), alternatives.end()), alternatives.end());
    if (alternatives.size() == 1)
        return alternatives.front();
    auto [entry, fresh] = sum_types.try_emplace(alternatives);
    if (fresh) {
        auto owner = add(SumType{});
        SumType sum;
        for (auto payload : alternatives)
            sum.variants.push_back(add(EnumVariant{owner, sum.variants.size(), payload}));
        type_as<SumType>(compents[static_cast<std::size_t>(owner)]) = std::move(sum);
        entry->second = owner;
    }
    return entry->second;
}

std::optional<CompentRef> Compctx::sum_variant(CompentRef owner, CompentRef payload) const {
    if (const auto* sum = type_if<SumType>(&(*this)[owner])) {
        auto found = std::ranges::find_if(sum->variants, [&](auto ref) {
            return std::get<EnumVariant>((*this)[ref]).payload == payload;
        });
        if (found != sum->variants.end())
            return *found;
    }
    return {};
}
} // namespace islang
