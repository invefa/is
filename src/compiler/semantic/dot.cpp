#include "elaborator.hpp"
#include "eval.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::elaborate_dot(const parser::Dot& dot, const semantic::Scope& env) {
    auto lhs = [&]() -> Result<EntRef> {
        const auto& syntax = parsent[dot.lhs];
        if (auto name = std::get_if<parser::Name>(&syntax.as); name && name->text == "_") {
            if (auto instance = env.construction_subject())
                return EntRef{*instance, syntax.span};
            return Diag{DiagId::invalid_operation, syntax.span,
                        "no construction subject for implicit field access"};
        }
        return use(dot.lhs, env);
    }();
    if (!lhs)
        return lhs.error();
    auto type = ctx.is_type(lhs->id) ? std::optional{lhs->id} : ctx.type_of_value(lhs->id);
    if (!type)
        return Diag{DiagId::invalid_operation, lhs->span, "dot requires a type or typed operand"};

    if (auto pointer = std::get_if<Pointer>(&ctx[*type]); pointer && lhs->id != *type) {
        type = pointer->target;
        lhs = EntRef{ctx.add(Dereference{*type, as_value(*lhs)}), lhs->span};
    }

    const auto& rhs      = parsent[dot.rhs];
    if (auto name = std::get_if<parser::Name>(&rhs.as); name && name->text.empty())
        return Diag{DiagId::expected_name, rhs.span, "missing member name"};
    if (auto name = std::get_if<parser::Name>(&rhs.as); name && name->text == "len" &&
        (std::holds_alternative<Array>(ctx[*type]) || std::holds_alternative<Slice>(ctx[*type]))) {
        if (lhs->id == *type) {
            if (auto array = std::get_if<Array>(&ctx[*type]))
                return ctx.intern_literal(Number{ValueType::usize,
                                                 static_cast<std::uint64_t>(array->extent)});
        } else {
            auto result = ctx.add(Expr{ctx.basetype(ValueType::usize), Length{as_value(*lhs)}});
            record(rhs.span, result, OccurrenceRole::expression);
            return result;
        }
    }
    std::optional<Span> declaration;
    auto        selector = [&]() -> Result<CompentRef> {
        if (auto name = std::get_if<parser::Name>(&rhs.as)) {
            if (auto member = lookup_member(*type, name->text)) {
                declaration = member->declaration;
                return interpret(member->target, rhs.span, Access::normal);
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
            return interpret(*member, rhs.span, Access::normal);
        }
        return elaborate_compent(dot.rhs, env);
    }();
    if (!selector)
        return selector.error();

    auto applied = [&](CompentRef result) {
        if (std::holds_alternative<parser::Name>(rhs.as))
            record(rhs.span, result, OccurrenceRole::reference, declaration);
        return result;
    };

    if (std::holds_alternative<Tuple>(ctx[*type]) || *type == Compctx::unit) {
        auto constant = eval_constant({*selector, rhs.span});
        if (!constant)
            return constant.error();
        auto position = ctx.integer_value(*constant);
        if (!position)
            return Diag{DiagId::invalid_operation, rhs.span,
                        "tuple position requires a compile-time integer"};
        auto tuple = std::get_if<Tuple>(&ctx[*type]);
        if (!tuple || *position < 0 || static_cast<std::uint64_t>(*position) >= tuple->parts.size())
            return Diag{DiagId::unknown_member, rhs.span, "tuple position is out of range"};
        auto part = tuple->parts[static_cast<std::size_t>(*position)];
        if (lhs->id == *type)
            return applied(part);
        return applied(ctx.add(ArrayIndex{part, *lhs, {*constant, rhs.span}}));
    }

    if (auto choice = std::get_if<Union>(&ctx[*type])) {
        if (lhs->id == *type)
            return Diag{DiagId::invalid_operation, lhs->span, "union member selection requires a value"};
        if (ctx.value_type_of(*type) != ValueType::union_)
            return Diag{DiagId::invalid_operation, lhs->span, "union has no supported runtime layout"};
        if (std::ranges::find(choice->regions, *selector) == choice->regions.end())
            return Diag{DiagId::unknown_member, rhs.span, "expected a stored union member"};
        return applied(ctx.add(UnionMember{*lhs, *selector}));
    }

    if (auto structure = std::get_if<Struct>(&ctx[*type])) {
        const auto& statics = structure->static_regions;
        if (std::find(statics.begin(), statics.end(), *selector) != statics.end())
            return applied(*selector);

        if (lhs->id == *type)
            return Diag{DiagId::invalid_operation, lhs->span,
                        "field selection requires a struct value"};
        if (std::find(structure->fields.begin(), structure->fields.end(), *selector) !=
            structure->fields.end())
            return applied(ctx.field_place(lhs->id, *selector));
        return Diag{DiagId::invalid_operation, rhs.span,
                    "dot operand is not a field of this struct"};
    }
    return Diag{DiagId::invalid_operation, rhs.span, "dot is not defined for these operands"};
}
} // namespace islang
