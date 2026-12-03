#include "pattern.hpp"
#include "compiler/compctx.hpp"
#include <utility>

namespace islang {
namespace {
template <class T, std::size_t... I>
constexpr std::uint64_t shape_bit(std::index_sequence<I...>) {
    return ((std::is_same_v<T, std::variant_alternative_t<I, Compent>> ?
        std::uint64_t{1} << I : 0) | ...);
}

constexpr auto shape_count = std::variant_size_v<Compent>;
static_assert(shape_count + 1 < 64);
constexpr auto variant_region = std::uint64_t{1} << (shape_count + 1);

template <class T>
constexpr std::uint64_t shape = shape_bit<T>(std::make_index_sequence<shape_count>{});

constexpr auto constructor_shapes = shape<StructInit> | shape<InstanceInit> |
    shape<ArrayInit> | shape<TupleInit> | shape<EnumInit> | shape<UnionInit>;
} // namespace

std::uint64_t scope_shape(bool comptime) {
    return comptime ? shape<ConstScope> : shape<Scope>;
}

std::uint64_t region_shape() {
    return shape<Region> | variant_region;
}

std::uint64_t literal_shape() {
    return std::uint64_t{1} << shape_count;
}

std::uint64_t expr_shape() {
    return literal_shape() | shape<Scope> | shape<Expr> | shape<Fn> | shape<FieldPlace> |
        shape<ArrayIndex> | shape<UnionMember> | shape<Dereference> | constructor_shapes;
}

std::uint64_t slice_shape() { return shape<Slice>; }
std::uint64_t pointer_shape() { return shape<Pointer>; }
std::uint64_t nominal_shape() { return shape<Type>; }
std::uint64_t sum_shape() { return shape<Sum>; }

std::uint64_t aggregate_shape(Kind kind) {
    switch (kind) {
        case Kind::space: return shape<Space>;
        case Kind::name: return shape<Name>;
        case Kind::concept_: return shape<Concept>;
        case Kind::structure: return shape<Struct>;
        case Kind::enumeration: return shape<Enum>;
        case Kind::union_: return shape<Union>;
        case Kind::tuple: return shape<Tuple> | shape<Unit>;
        case Kind::pack: return shape<Pack>;
        case Kind::array: return shape<Array>;
        case Kind::pattern: return shape<Pattern>;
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
        return shape<Unit> | literal_shape();
    if (ctx.is_literal(id))
        return literal_shape();
    const auto exact = std::uint64_t{1} << ctx[id].index();
    if (const auto* variant = std::get_if<EnumVariant>(&ctx[id]); variant && variant->region)
        return exact | variant_region;
    return exact;
}

void bind_primitive_patterns(Compctx& ctx, semantic::Scope& builtins) {
    Space primitives;
    const std::pair<std::string_view, std::uint64_t> shapes[]{
        {"Basetype", shape<Basetype>}, {"Unit", shape<Unit>}, {"Name", shape<Name>},
        {"Space", shape<Space>}, {"Struct", shape<Struct>}, {"Tuple", shape<Tuple>},
        {"Pack", shape<Pack>}, {"Array", shape<Array>}, {"Slice", shape<Slice>}, {"Pointer", pointer_shape()},
        {"Sum", shape<Sum>},
        {"Enum", shape<Enum>}, {"EnumVariant", shape<EnumVariant>}, {"Union", shape<Union>}, {"Nominal", shape<Type>},
        {"FnType", shape<FnType>}, {"FnProto", shape<FnProto>}, {"Fn", shape<Fn>},
        {"Form", shape<Form>}, {"Pattern", shape<Pattern>}, {"Concept", shape<Concept>}, {"Computation", shape<Expr>},
        {"Region", shape<Region>}, {"FieldPlace", shape<FieldPlace>}, {"ArrayIndex", shape<ArrayIndex>},
        {"UnionMember", shape<UnionMember>}, {"Dereference", shape<Dereference>},
        {"StructInit", shape<StructInit>}, {"InstanceInit", shape<InstanceInit>},
        {"TupleInit", shape<TupleInit>}, {"ArrayInit", shape<ArrayInit>},
        {"EnumInit", shape<EnumInit>}, {"UnionInit", shape<UnionInit>},
    };
    for (const auto& [name, mask] : shapes)
        primitives.exports.emplace_back(std::string(name), ctx.add(
            Pattern{PatternOp::shape, {}, {}, {}, mask}));
    builtins.bindings.emplace_back("Primitive", ctx.add(std::move(primitives)));
}
} // namespace islang
