#include "kind.hpp"
#include "compiler/compctx.hpp"

namespace islang {
namespace {
struct KindName {
    std::string_view name, member;
    Kind kind;
};

constexpr KindName kind_names[]{
    {"type", "Type", Kind::type},
    {"basetype", "Basetype", Kind::basetype},
    {"literal", "Literal", Kind::literal},
    {"construct", "Construct", Kind::construct},
    {"expr", "Expr", Kind::expr},
    {"region", "Region", Kind::region},
    {"name", "Name", Kind::name},
    {"scope", "Scope", Kind::scope},
    {"constscope", "Constscope", Kind::constscope},
    {"space", "Space", Kind::space},
    {"struct", "Struct", Kind::structure},
    {"tuple", "Tuple", Kind::tuple},
    {"array", "Array", Kind::array},
    {"enum", "Enum", Kind::enumeration},
    {"union", "Union", Kind::union_},
    {"fntype", "FnType", Kind::fntype},
    {"fnproto", "FnProto", Kind::fnproto},
    {"fn", "Fn", Kind::fn},
    {"form", "Form", Kind::form},
    {"kind", "Kind", Kind::kind},
};
} // namespace

std::optional<Kind> kind_reference(const parser::Parsent& source, parser::ParsentRef ref) {
    const auto& syntax = source[ref];
    if (const auto* name = std::get_if<parser::Name>(&syntax.as);
        name && syntax.span.begin == syntax.span.end) {
        for (const auto& item : kind_names)
            if (name->text == item.name)
                return item.kind;
    }
    if (const auto* path = std::get_if<parser::Path>(&syntax.as); path && path->names.size() == 1) {
        const auto* base = std::get_if<parser::Name>(&source[path->base].as);
        if (base && base->builtin && base->text == "Kinds")
            for (const auto& item : kind_names)
                if (path->names.front().text == item.member)
                    return item.kind;
    }
    return {};
}

bool fits_kind(CompentRef id, Kind kind, const Compctx& ctx) {
    const auto& compent = ctx[id];
    switch (kind) {
        case Kind::type:        return ctx.is_type(id);
        case Kind::basetype:    return std::holds_alternative<Basetype>(compent);
        case Kind::literal:     return ctx.is_literal(id);
        case Kind::construct:
            return !ctx.is_literal(id) &&
                   (std::holds_alternative<StructInit>(compent) ||
                    std::holds_alternative<InstanceInit>(compent) ||
                    std::holds_alternative<ArrayInit>(compent) ||
                    std::holds_alternative<TupleInit>(compent) ||
                    std::holds_alternative<EnumInit>(compent) ||
                    std::holds_alternative<UnionInit>(compent));
        case Kind::expr:
            return std::holds_alternative<Expr>(compent) || std::holds_alternative<Scope>(compent) ||
                   fits_kind(id, Kind::construct, ctx) ||
                   std::holds_alternative<UnionMember>(compent) ||
                   std::holds_alternative<Dereference>(compent) ||
                   std::holds_alternative<ArrayIndex>(compent) || fits_kind(id, Kind::literal, ctx);
        case Kind::region:      return ctx.region_of(id) != nullptr;
        case Kind::name:        return std::holds_alternative<Name>(compent);
        case Kind::scope:       return std::holds_alternative<Scope>(compent);
        case Kind::constscope:  return std::holds_alternative<ConstScope>(compent);
        case Kind::space:       return std::holds_alternative<Space>(compent);
        case Kind::structure:   return std::holds_alternative<Struct>(compent);
        case Kind::tuple:       return std::holds_alternative<Tuple>(compent) || id == Compctx::unit;
        case Kind::array:       return std::holds_alternative<Array>(compent);
        case Kind::enumeration: return std::holds_alternative<Enum>(compent);
        case Kind::union_:      return std::holds_alternative<Union>(compent);
        case Kind::fntype:      return std::holds_alternative<FnType>(compent);
        case Kind::fnproto:     return std::holds_alternative<FnProto>(compent);
        case Kind::fn:          return std::holds_alternative<Fn>(compent);
        case Kind::form:        return std::holds_alternative<Form>(compent);
        case Kind::kind:        return std::holds_alternative<Kind>(compent);
    }
    return false;
}

std::optional<Kind> compent_kind(CompentRef id, const Compctx& ctx) {
    constexpr Kind selectors[]{
        Kind::kind, Kind::name, Kind::literal, Kind::construct, Kind::region, Kind::constscope, Kind::space,
        Kind::scope, Kind::fn, Kind::fnproto, Kind::fntype, Kind::form, Kind::structure,
        Kind::enumeration, Kind::union_, Kind::array, Kind::tuple, Kind::basetype, Kind::type,
        Kind::expr,
    };
    for (auto kind : selectors)
        if (fits_kind(id, kind, ctx))
            return kind;
    return {};
}

std::string_view kind_spelling(Kind kind) {
    for (const auto& item : kind_names)
        if (kind == item.kind)
            return item.name;
    return {};
}

std::string_view kind_member(Kind kind) {
    for (const auto& item : kind_names)
        if (kind == item.kind)
            return item.member;
    return {};
}

void bind_kinds(Compctx& ctx, semantic::Scope& builtins) {
    Space kinds;
    for (const auto& item : kind_names) {
        auto id = ctx.add(item.kind);
        kinds.exports.emplace_back(std::string(item.member), id);
    }
    builtins.bindings.emplace_back("Kinds", ctx.add(std::move(kinds)));
}

CompentRef builtin_kind(const Compctx& ctx, const semantic::Scope& builtins, Kind kind) {
    const auto& kinds = std::get<Space>(ctx[*lookup(builtins.bindings, "Kinds")]);
    return *lookup(kinds.exports, kind_member(kind));
}
} // namespace islang
