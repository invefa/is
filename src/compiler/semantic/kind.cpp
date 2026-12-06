#include "kind.hpp"
#include "compiler/compctx.hpp"
#include <algorithm>

namespace islang {
namespace {
struct KindName {
    std::string_view name, member;
    Kind kind;
    std::string_view keyword{};
};

constexpr KindName kind_names[]{
    {"type", "Type", Kind::type, "type"},
    {"basetype", "BaseType", Kind::basetype},
    {"literal", "Literal", Kind::literal, "const"},
    {"construct", "Construct", Kind::construct},
    {"expr", "Expr", Kind::expr},
    {"region", "Region", Kind::region, "let"},
    {"name", "Name", Kind::name},
    {"scope", "Scope", Kind::scope},
    {"constscope", "Constscope", Kind::constscope},
    {"space", "Space", Kind::space, "space"},
    {"struct", "Struct", Kind::structure, "struct"},
    {"tuple", "Tuple", Kind::tuple},
    {"pack", "Pack", Kind::pack},
    {"array", "Array", Kind::array},
    {"enum", "Enum", Kind::enumeration, "enum"},
    {"union", "Union", Kind::union_, "union"},
    {"sumtype", "SumType", Kind::sumtype},
    {"fntype", "FnType", Kind::fntype},
    {"fnproto", "FnProto", Kind::fnproto},
    {"fn", "Fn", Kind::fn, "fn"},
    {"form", "Form", Kind::form, "form"},
    {"kind", "Kind", Kind::kind},
    {"pattern", "Pattern", Kind::pattern, "patt"},
    {"concept", "Concept", Kind::concept_, "concept"},
    {"place", "Place", Kind::place},
    {"token", "Token", Kind::token, "token"},
    {"tokens", "Tokens", Kind::tokens, "tokens"},
};

// Classification for diagnostics and isprim uses patterns decidable without elaboration.
bool matches_category(const Patt& pattern, CompentRef id, std::uint64_t shape, const Compctx& ctx) {
    if (pattern.op == PattOp::exact)
        return pattern.operand == id;
    if (pattern.op == PattOp::either)
        return std::ranges::any_of(pattern.parts, [&](auto part) {
            return matches_category(std::get<Patt>(ctx[part]), id, shape, ctx);
        });
    return (pattern.category_mask() & shape) != 0;
}
} // namespace

std::optional<Kind> kind_reference(const parser::Parsent& source, parser::ParsentRef ref) {
    const auto& syntax = source[ref];
    if (const auto* keyword = std::get_if<parser::KindKeyword>(&syntax.as))
        return keyword->kind;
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

std::optional<Kind> constraint_kind(CompentRef id, const Compctx& ctx) {
    if (auto pattern = std::get_if<Patt>(&ctx[id]))
        return pattern->category;
    return std::nullopt;
}

std::optional<Kind> compent_kind(CompentRef id, const Compctx& ctx) {
    constexpr Kind selectors[]{
        Kind::pattern, Kind::concept_, Kind::name, Kind::literal, Kind::construct, Kind::region,
        Kind::constscope, Kind::space, Kind::scope, Kind::fn, Kind::fnproto, Kind::fntype, Kind::form,
        Kind::structure, Kind::enumeration, Kind::union_, Kind::sumtype, Kind::array, Kind::tuple,
        Kind::pack, Kind::basetype, Kind::type, Kind::expr, Kind::token, Kind::tokens,
    };
    const auto shape = compent_shape(id, ctx);
    for (auto kind : selectors)
        if (const auto* pattern = std::get_if<Patt>(&ctx[ctx.kind_pattern(kind)]);
            pattern && matches_category(*pattern, id, shape, ctx))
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

std::string_view kind_keyword(Kind kind) {
    for (const auto& item : kind_names)
        if (item.kind == kind)
            return item.keyword;
    return {};
}

std::optional<Kind> keyword_kind(std::string_view keyword) {
    if (!keyword.empty())
        for (const auto& item : kind_names)
            if (item.keyword == keyword)
                return item.kind;
    return {};
}

Status bind_kinds(Compctx& ctx, semantic::LexicalScope& builtins, CompentRef definition) {
    auto kinds = std::get<Space>(ctx[definition]);
    for (const auto& item : kind_names) {
        auto member = std::ranges::find(kinds.exports, item.member, &Binding::name);
        if (member == kinds.exports.end())
            return Diag{DiagId::invalid_operation, {}, "missing prelude kind " + std::string(item.member)};
        const auto* pattern = std::get_if<Patt>(&ctx[member->target]);
        if (!pattern)
            return Diag{DiagId::invalid_operation, {},
                        "prelude kind " + std::string(item.member) + " requires a pattern"};
        if (ctx.kind_pattern(item.kind) != member->target)
            member->target = ctx.register_kind(item.kind, *pattern);
        member->declaration.reset();
        member->retained_name.reset();
    }
    builtins.bindings.emplace_back("Kinds", ctx.add(std::move(kinds)));
    return std::monostate{};
}

CompentRef builtin_kind(const Compctx& ctx, const semantic::LexicalScope&, Kind kind) {
    return ctx.kind_pattern(kind);
}
} // namespace islang
