#pragma once
#include "base/value.hpp"
#include "compiler/semantic/compent.hpp"
#include <array>
#include <map>
#include <set>
#include <span>

namespace islang {
enum class PlaceAccess { immutable, writable };

struct PlaceInfo {
    CompentRef root;
    PlaceAccess access;

    bool may_write() const { return access != PlaceAccess::immutable; }
};

struct PlaceIndex {
    EntRef source;
    std::optional<std::size_t> field_position;
};

struct PlaceProjection {
    EntRef base;
    PlaceIndex index;
};

class Compctx {
    std::vector<Compent> compents{
        Type{BaseType{ValueType::i32}},
        Type{Unit{}},
        Type{BaseType{ValueType::boolean}},
        Literal{false},
        Literal{true},
        Type{BaseType{ValueType::i64}},
        Type{BaseType{ValueType::never}},
        Type{BaseType{ValueType::str}},
    };
    std::map<Scalar, CompentRef>                                         literals;
    std::map<std::pair<CompentRef, std::vector<CompentRef>>, CompentRef> constants;
    std::map<CompentRef, CompentRef> implicit_initializers;
    std::set<CompentRef> composite_literals;
    std::optional<CompentRef> empty_pack;
    std::array<CompentRef, static_cast<std::size_t>(Kind::count)> kind_patterns{};
    std::map<PattKey, std::size_t>                                     patterns;
    std::map<std::pair<std::string, std::optional<CompentRef>>, CompentRef> retained_names;
    std::map<ValueType, CompentRef> basetypes{{ValueType::i32, CompentRef{0}},
                                              {ValueType::i64, CompentRef{5}},
                                              {ValueType::boolean, CompentRef{2}},
                                              {ValueType::str, CompentRef{7}}};
    std::map<std::pair<CompentRef, CompentRef>, CompentRef> field_places;
    std::map<std::vector<CompentRef>, CompentRef> sum_types;
    std::vector<CompentRef> created_regions;
    std::map<CompentRef, Span> private_entities;
    std::set<CompentRef> public_entities;
    std::map<std::string, std::map<std::pair<CompentRef, CompentRef>, CompentRef>, std::less<>> scalar_operators;
    std::set<std::pair<CompentRef, std::size_t>> type_modules;
    std::size_t region_observers{};
    bool equivalent_regions(const std::vector<CompentRef>& left_regions, const Bindings& left_names,
                            const std::vector<CompentRef>& right_regions,
                            const Bindings&                right_names) const;

public:
    static constexpr CompentRef i32_type{0};
    static constexpr CompentRef unit{1};
    static constexpr CompentRef bool_type{2};
    static constexpr CompentRef i64_type{5};
    static constexpr CompentRef never_type{6};
    static constexpr CompentRef str_type{7};

    Compctx();

    bool register_scalar_operator(std::string_view spelling, CompentRef left, CompentRef right, CompentRef fn) {
        return scalar_operators[std::string(spelling)].try_emplace(std::pair{left, right}, fn).second;
    }
    std::optional<CompentRef> scalar_operator(std::string_view spelling, CompentRef left, CompentRef right) const {
        const auto group = scalar_operators.find(spelling);
        if (group != scalar_operators.end())
            if (const auto candidate = group->second.find({left, right}); candidate != group->second.end())
                return candidate->second;
        return {};
    }

    CompentRef basetype(ValueType type) const {
        return basetypes.at(type);
    }

    static constexpr CompentRef boolean(bool value) {
        return value ? CompentRef{4} : CompentRef{3};
    }

    ValueType                   basetype_kind(CompentRef id) const;
    std::string describe_type(CompentRef id, std::span<const std::string_view> aliases = {},
                              unsigned depth = 0) const;
    std::string describe_compent(CompentRef id) const;
    std::optional<std::int64_t> integer_value(CompentRef id) const;

    // CompentRef stays valid when the compent table grows. A borrowed Compent can be invalidated.
    const Compent& operator[](CompentRef id) const {
        return compents[static_cast<std::size_t>(id)];
    }

    CompentRef add(Compent value);

    template <class Facet> requires std::is_constructible_v<TypeAs, Facet>
    CompentRef add(Facet facet) {
        return add(Type{TypeAs{std::move(facet)}});
    }

    CompentRef kind_pattern(Kind kind) const {
        return kind_patterns[static_cast<std::size_t>(kind)];
    }

    CompentRef register_kind(Kind kind, Patt pattern);

    class RegionCreations {
        Compctx& ctx;
        std::size_t begin;

    public:
        explicit RegionCreations(Compctx& ctx);
        ~RegionCreations();
        RegionCreations(const RegionCreations&) = delete;
        RegionCreations& operator=(const RegionCreations&) = delete;

        bool contains(CompentRef region) const;
    };

    std::size_t size() const {
        return compents.size();
    }

    void set_static(CompentRef id) {
        std::get<Region>(compents[static_cast<std::size_t>(id)]).is_static = true;
    }

    void inherit_region_access(CompentRef id) {
        std::get<Region>(compents[static_cast<std::size_t>(id)]).access = RegionAccess::inherited;
    }

    void set_region_access(CompentRef id, RegionAccess access) {
        std::get<Region>(compents[static_cast<std::size_t>(id)]).access = access;
    }

    void set_region_initial(CompentRef id, EntRef initial) {
        std::get<Region>(compents[static_cast<std::size_t>(id)]).initial = initial;
    }

    void set_concept_result(CompentRef id, bool satisfied) {
        std::get<Concept>(compents[static_cast<std::size_t>(id)]).satisfied = satisfied;
    }

    void bind_name(CompentRef id, CompentRef target) {
        std::get<Name>(compents[static_cast<std::size_t>(id)]).target = target;
    }

    void expose_entity(CompentRef id) { public_entities.insert(id); }
    bool binding_exposed(CompentRef id) const { return public_entities.contains(id); }
    void define_type_in(CompentRef id, std::size_t module) { type_modules.emplace(id, module); }
    bool type_defined_in(CompentRef id, std::size_t module) const {
        return type_modules.contains({id, module});
    }
    void protect_entity(CompentRef id, Span owner) { private_entities.try_emplace(id, owner); }
    bool capture_visible(CompentRef id, Span use) const;

    void complete_fn(CompentRef id, EntRef body, std::optional<ExitId> target) {
        auto& fn         = std::get<Fn>(compents[static_cast<std::size_t>(id)]);
        fn.body          = body;
        fn.return_target = target;
    }

    void set_fn_signature(CompentRef id, CompentRef signature);

    ConstScope& constscope(CompentRef id) {
        return std::get<ConstScope>(compents[static_cast<std::size_t>(id)]);
    }

    CompentRef intern_literal(Scalar value);
    CompentRef intern_constant(CompentRef type, std::vector<CompentRef> parts, Compent value);
    bool       is_literal(CompentRef id) const;
    CompentRef intern_name(std::string spelling, std::optional<CompentRef> target);
    bool       is_type(CompentRef id) const;
    std::optional<CompentRef> find_field_place(CompentRef base, CompentRef field) const;
    std::size_t               field_position(const FieldPlace& place) const;
    CompentRef                field_place(CompentRef base, CompentRef field);
    const Region*             region_of(CompentRef id) const;
    std::optional<EntRef>     implicit_initializer(CompentRef type, Span span) const;
    std::optional<EntRef>     field_initializer(CompentRef field, std::span<const EntRef> arguments,
                                                std::size_t position, Span span,
                                                bool use_defaults = true) const;
    std::optional<PlaceInfo>  place_of(CompentRef id) const;
    std::optional<PlaceProjection> place_projection(EntRef target) const;
    bool                      writable(CompentRef id) const;

    template <class T> CompentRef intern_type(T type) {
        for (std::size_t i = 0; i < compents.size(); ++i)
            if (const auto* prior = type_if<T>(&compents[i]); prior && *prior == type)
                return CompentRef{i};
        return add(std::move(type));
    }

    CompentRef                intern_pack(Pack value);
    CompentRef                intern_struct(Struct value);
    CompentRef                intern_union(Union value);
    CompentRef                intern_enum(const std::vector<CompentRef>& regions, const Bindings& members);
    CompentRef                intern_sum(std::span<const CompentRef> types);
    std::optional<CompentRef> sum_variant(CompentRef owner, CompentRef payload) const;
    std::optional<CompentRef> type_of_value(CompentRef id) const;
    ValueType                 value_basetype(CompentRef id) const;
};
} // namespace islang
