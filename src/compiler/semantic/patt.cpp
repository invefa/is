#include "patt.hpp"
#include "compiler/compctx.hpp"
#include <utility>

namespace islang {
namespace {
template <class T, class Variant, std::size_t... I>
constexpr std::uint64_t shape_bit(std::index_sequence<I...>, std::size_t offset) {
    return ((std::is_same_v<T, std::variant_alternative_t<I, Variant>> ?
        std::uint64_t{1} << (offset + I) : 0) | ...);
}

constexpr auto shape_count = std::variant_size_v<Compent>;
constexpr auto type_shape_count = std::variant_size_v<TypeAs>;
constexpr auto special_shapes = shape_count + type_shape_count;
static_assert(special_shapes + 1 < 64);
constexpr auto variant_region = std::uint64_t{1} << (special_shapes + 1);

template <class T>
constexpr std::uint64_t shape = shape_bit<T, Compent>(std::make_index_sequence<shape_count>{}, 0) |
    shape_bit<T, TypeAs>(std::make_index_sequence<type_shape_count>{}, shape_count);

constexpr auto constructor_shapes = shape<StructInit> | shape<InstanceInit> |
    shape<ArrayInit> | shape<TupleInit> | shape<EnumInit> | shape<UnionInit>;
} // namespace

PattKey patt_key(const Patt& pattern, const Compctx& ctx) {
    PattKey key{pattern.op, {}, {}, pattern.capture ? pattern.capture->text : "",
        pattern.shapes, pattern.writable, {}, pattern.binding_kind, pattern.gaps,
        pattern.unordered, {}, pattern.operation, pattern.reference ? pattern.reference->text : "",
        pattern.signature_kind, pattern.relations, pattern.repeats, pattern.span, {}};
    if (pattern.lexical)
        for (const auto& item : pattern.lexical->items)
            key.lexical.emplace_back(item.token ? item.token->spelling : "", item.pattern
                ? std::optional{std::get<Patt>(ctx[*item.pattern]).identity} : std::nullopt);
    for (auto child : pattern.parts)
        key.parts.push_back(std::get<Patt>(ctx[child]).identity);
    for (const auto& child : pattern.tuple_indices)
        key.tuple_indices.push_back(child ? std::optional{std::get<Patt>(ctx[*child]).identity} : std::nullopt);
    for (const auto& field : pattern.fields)
        key.fields.emplace_back(field.name, field.position);
    if (pattern.operand) {
        const auto* child = std::get_if<Patt>(&ctx[*pattern.operand]);
        key.operand = {child != nullptr, child ? child->identity : static_cast<std::size_t>(*pattern.operand)};
    }
    return key;
}

std::uint64_t scope_shape(bool comptime) {
    return comptime ? shape<ConstScope> : shape<Scope>;
}

std::uint64_t region_shape() {
    return shape<Region> | variant_region;
}

std::uint64_t literal_shape() {
    return std::uint64_t{1} << special_shapes;
}

std::uint64_t expr_shape() {
    return literal_shape() | shape<Scope> | shape<Expr> | shape<Fn> | shape<FieldPlace> |
        shape<ArrayIndex> | shape<UnionMember> | shape<Dereference> | constructor_shapes;
}

std::uint64_t slice_shape() { return shape<Slice>; }
std::uint64_t pointer_shape() { return shape<Pointer>; }
std::uint64_t nominal_shape() { return shape<Nominal>; }
std::uint64_t sum_shape() { return shape<SumType>; }

std::uint64_t aggregate_shape(Kind kind) {
    switch (kind) {
        case Kind::type: return shape<Type>;
        case Kind::space: return shape<Space>;
        case Kind::name: return shape<Name>;
        case Kind::concept_: return shape<Concept>;
        case Kind::structure: return shape<Struct>;
        case Kind::enumeration: return shape<Enum>;
        case Kind::union_: return shape<Union>;
        case Kind::tuple: return shape<Tuple> | shape<Unit>;
        case Kind::pack: return shape<Pack>;
        case Kind::array: return shape<Array>;
        case Kind::pattern: return shape<Patt>;
        case Kind::fntype: return shape<FnType>;
        case Kind::fnproto: return shape<FnProto>;
        case Kind::fn: return shape<Fn>;
        case Kind::form: return shape<Form>;
        case Kind::construct: return constructor_shapes;
        default: return 0;
    }
}

std::uint64_t compent_shape(CompentRef id, const Compctx& ctx) {
    if (id == Compctx::unit)
        return shape<Type> | shape<Unit> | literal_shape();
    if (ctx.is_literal(id))
        return literal_shape();
    const auto exact = std::uint64_t{1} << ctx[id].index();
    if (const auto* type = std::get_if<Type>(&ctx[id]))
        return exact | (std::uint64_t{1} << (shape_count + type->as.index()));
    if (const auto* variant = std::get_if<EnumVariant>(&ctx[id]); variant && variant->region)
        return exact | variant_region;
    return exact;
}

void bind_primitive_patterns(Compctx& ctx, semantic::LexicalScope& builtins) {
    Space primitives;
    const std::pair<std::string_view, std::uint64_t> shapes[]{
        {"BaseType", shape<BaseType>}, {"Base", shape<BaseType>}, {"Basetype", shape<BaseType>},
        {"Unit", shape<Unit>}, {"Name", shape<Name>},
        {"Space", shape<Space>}, {"Struct", shape<Struct>}, {"Tuple", shape<Tuple>},
        {"Pack", shape<Pack>}, {"Array", shape<Array>}, {"Slice", shape<Slice>}, {"Pointer", pointer_shape()},
        {"SumType", shape<SumType>}, {"Sum", shape<SumType>},
        {"Enum", shape<Enum>}, {"EnumVariant", shape<EnumVariant>}, {"Union", shape<Union>}, {"Nominal", shape<Nominal>},
        {"FnType", shape<FnType>}, {"FnProto", shape<FnProto>}, {"Fn", shape<Fn>},
        {"Form", shape<Form>}, {"Pattern", shape<Patt>}, {"Concept", shape<Concept>}, {"Computation", shape<Expr>},
        {"Region", shape<Region>}, {"FieldPlace", shape<FieldPlace>}, {"ArrayIndex", shape<ArrayIndex>},
        {"UnionMember", shape<UnionMember>}, {"Dereference", shape<Dereference>},
        {"StructInit", shape<StructInit>}, {"InstanceInit", shape<InstanceInit>},
        {"TupleInit", shape<TupleInit>}, {"ArrayInit", shape<ArrayInit>},
        {"EnumInit", shape<EnumInit>}, {"UnionInit", shape<UnionInit>},
    };
    primitives.exports.emplace_back("Type",
        ctx.register_kind(Kind::type, Patt{PattOp::shape, {}, {}, {}, shape<Type>}));
    for (const auto& [name, mask] : shapes)
        primitives.exports.emplace_back(std::string(name), ctx.add(
            Patt{PattOp::shape, {}, {}, {}, mask}));
    builtins.bindings.emplace_back("Primitive", ctx.add(std::move(primitives)));
}
} // namespace islang
