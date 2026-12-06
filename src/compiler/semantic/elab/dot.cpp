#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <algorithm>

namespace islang {
namespace {
const Bindings* type_members(const Compent& compent) {
    if (const auto* space = std::get_if<Space>(&compent))
        return &space->exports;
    if (const auto* structure = type_if<Struct>(&compent))
        return &structure->members;
    if (const auto* choice = type_if<Union>(&compent))
        return &choice->members;
    return nullptr;
}
} // namespace

void Elaborator::record_type_path(Span range, CompentRef type, const semantic::LexicalScope& env) const {
    if (!trace || is_form_instantiation(range))
        return;

    auto unwrap = [&](CompentRef id) {
        std::set<CompentRef> visited;
        while (const auto* name = std::get_if<Name>(&ctx[id])) {
            if (!name->target || !visited.insert(id).second)
                break;
            id = *name->target;
        }
        return id;
    };
    std::set<std::string_view> names;
    std::vector<std::pair<CompentRef, std::string>> paths;
    auto add = [&](const Binding& binding, std::string prefix) {
        paths.emplace_back(unwrap(binding.target), std::move(prefix) + binding.name);
    };
    for (auto scope = &env; scope; scope = scope->parent)
        for (const auto& binding : scope->bindings)
            if (binding.name != "_" && names.insert(binding.name).second)
                add(binding, {});

    // Visit bare names before qualified ones and follow only visible members.
    std::set<CompentRef> visited;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        auto [id, spelling] = paths[i];
        if (id == type) {
            trace->type_paths.insert_or_assign({range.begin, range.end}, std::move(spelling));
            return;
        }
        if (const auto* members = type_members(ctx[id]); members && visited.insert(id).second)
            for (const auto& member : *members)
                add(member, spelling + "::");
    }
}

void Elaborator::record_dot_selection(parser::ParsentRef ref, SemanticTrace::DotSelection selection) {
    if (trace && !is_form_instantiation(parsent[ref].span))
        trace->dot_selections.insert_or_assign(ref, selection);
}

Result<CompentRef> Elaborator::elaborate_dot(parser::ParsentRef ref, const parser::Dot& dot,
                                           const semantic::LexicalScope& env) {
    auto lhs = [&]() -> Result<EntRef> {
        const auto& syntax = parsent[dot.lhs];
        if (auto name = std::get_if<parser::Name>(&syntax.as); name && name->text == "_") {
            if (auto instance = env.construction_subject())
                return EntRef{*instance, syntax.span};
            return Diag{DiagId::invalid_operation, syntax.span,
                        "no construction subject for implicit field access"};
        }
        return resolve_compent(dot.lhs, env);
    }();
    if (!lhs)
        return lhs.error();
    const bool pack = std::holds_alternative<Pack>(ctx[lhs->id]);
    auto type = pack || ctx.is_type(lhs->id) ? std::optional{lhs->id} : ctx.type_of_value(lhs->id);
    if (!type)
        return Diag{DiagId::invalid_operation, lhs->span, "dot requires a type or typed operand"};

    if (auto pointer = type_if<Pointer>(&ctx[*type]); pointer && lhs->id != *type) {
        type = pointer->target;
        lhs = EntRef{ctx.add(Dereference{*type, read_value(*lhs)}), lhs->span};
    }

    const auto& rhs      = parsent[dot.rhs];
    if (auto name = std::get_if<parser::Name>(&rhs.as); name && name->text.empty())
        return Diag{DiagId::expected_name, rhs.span, "missing member name"};
    if (auto name = std::get_if<parser::Name>(&rhs.as); name && name->text == "len" &&
        (has_type<Array>(ctx[*type]) || has_type<Slice>(ctx[*type]))) {
        if (lhs->id == *type) {
            if (auto array = type_if<Array>(&ctx[*type])) {
                auto result = ctx.intern_literal(Number{ValueType::usize,
                                                        static_cast<std::uint64_t>(array->extent)});
                record(rhs.span, result, OccurrenceRole::reference);
                return result;
            }
        } else {
            auto result = ctx.add(Expr{ctx.basetype(ValueType::usize), Length{read_value(*lhs)}});
            record(rhs.span, result, OccurrenceRole::reference);
            return result;
        }
    }
    using SelectorKind = SemanticTrace::SelectorKind;
    std::optional<Span> declaration;
    std::optional<SelectorKind> named_selection;
    auto        selector = [&]() -> Result<CompentRef> {
        if (auto name = std::get_if<parser::Name>(&rhs.as)) {
            if (auto member = lookup_member(*type, name->text, name->span, &env)) {
                declaration = member->declaration;
                named_selection = SelectorKind::member;
                return interpret(member->target, rhs.span, Access::normal, &env);
            }
        }

        // Parentheses keep a name lexical. They can also surround a qualified selector.
        auto ref = dot.rhs;
        while (auto group = std::get_if<parser::Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        if (auto path = std::get_if<parser::Path>(&parsent[ref].as)) {
            auto member = elaborate_path(*path, env, *type);
            if (!member)
                return member.error();
            return interpret(*member, rhs.span, Access::normal, &env);
        }
        auto resolved = elaborate_compent(dot.rhs, env);
        if (!resolved && resolved.error().code == DiagId::unknown_name) {
            if (auto name = std::get_if<parser::Name>(&rhs.as); name && !env.resolve(name->text))
                return missing_member(*type, *name, &env);
        }
        if (resolved && std::holds_alternative<parser::Name>(rhs.as))
            named_selection = SelectorKind::lexical;
        return resolved;
    }();
    if (!selector)
        return selector.error();

    auto applied = [&](CompentRef result, std::optional<std::int64_t> position = {}) {
        if ((declaration || !std::holds_alternative<parser::Name>(rhs.as)) &&
            (has_type<Struct>(ctx[*type]) || has_type<Union>(ctx[*type])))
            record_type_path(rhs.span, *type, env);
        if (std::holds_alternative<parser::Name>(rhs.as))
            record(rhs.span, result, OccurrenceRole::reference, declaration);
        if (named_selection)
            record_dot_selection(ref, {*named_selection, position});
        return result;
    };

    if (pack || has_type<Tuple>(ctx[*type]) || *type == Compctx::unit) {
        auto constant = eval_constant({*selector, rhs.span});
        if (!constant)
            return constant.error();
        auto position = ctx.integer_value(*constant);
        if (!position)
            return Diag{DiagId::invalid_operation, rhs.span,
                        "tuple position requires a compile-time integer"};
        const auto* tuple = type_if<Tuple>(&ctx[*type]);
        const auto* parts = pack ? &std::get<Pack>(ctx[*type]).parts : tuple ? &tuple->parts : nullptr;
        if (!parts || *position < 0 || static_cast<std::uint64_t>(*position) >= parts->size())
            return unavailable_member({DiagId::unknown_member, rhs.span, "tuple position is out of range"}, env);
        auto part = (*parts)[static_cast<std::size_t>(*position)];
        if (lhs->id == *type)
            return applied(part, *position);
        return applied(ctx.add(ArrayIndex{part, *lhs, {*constant, rhs.span}}), *position);
    }

    if (auto choice = type_if<Union>(&ctx[*type])) {
        if (lhs->id == *type)
            return Diag{DiagId::invalid_operation, lhs->span, "union member selection requires a value"};
        if (isvm::type_representation(*type, ctx) != ValueType::union_)
            return Diag{DiagId::invalid_operation, lhs->span, "union has no supported runtime layout"};
        if (std::ranges::find(choice->regions, *selector) == choice->regions.end())
            return unavailable_member({DiagId::unknown_member, rhs.span, "expected a stored union member"}, env);
        return applied(ctx.add(UnionMember{*lhs, *selector}));
    }

    if (auto structure = type_if<Struct>(&ctx[*type])) {
        const auto& statics = structure->static_regions;
        if (std::find(statics.begin(), statics.end(), *selector) != statics.end())
            return applied(*selector);

        if (lhs->id == *type)
            return Diag{DiagId::invalid_operation, lhs->span,
                        "field selection requires a struct value"};
        std::vector<CompentRef> path;
        auto root = *selector;
        while (const auto* relative = std::get_if<FieldPlace>(&ctx[root])) {
            path.push_back(relative->field);
            root = relative->base;
        }
        if (std::ranges::find(structure->fields, root) != structure->fields.end()) {
            auto place = ctx.field_place(lhs->id, root);
            for (auto step = path.rbegin(); step != path.rend(); ++step)
                place = ctx.field_place(place, *step);
            return applied(place);
        }
        return Diag{DiagId::invalid_operation, rhs.span,
                    "dot operand is not a field of this struct"};
    }
    return Diag{DiagId::invalid_operation, rhs.span, "dot is not defined for these operands"};
}
} // namespace islang
