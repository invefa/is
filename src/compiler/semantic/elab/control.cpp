#include "elaborator.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::conditional(const parser::Conditional& syntax,
                                           const semantic::LexicalScope& env, Span span,
                                           std::optional<CompentRef> expected) {
    auto condition = runtime_value(syntax.condition, env);
    if (!condition)
        return condition.error();
    if (ctx.value_basetype(condition->id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, condition->span,
                    "expected bool condition, found " + ctx.describe_type(*ctx.type_of_value(condition->id))};

    // Both arms must type-check, even when the condition is known at compile time.
    auto consequent = runtime_value(syntax.consequent, env, expected);
    if (!consequent)
        return consequent.error();

    EntRef alternative{Compctx::unit, span};
    if (syntax.alternative) {
        auto value = runtime_value(*syntax.alternative, env, expected);
        if (!value)
            return value.error();
        alternative = *value;
    }
    if (!syntax.alternative && expected && has_type<SumType>(ctx[*expected])) {
        auto value = inject_sum(alternative, *expected);
        if (!value)
            return value.error();
        alternative = *value;
    }

    auto then_type = *ctx.type_of_value(consequent->id);
    auto else_type = *ctx.type_of_value(alternative.id);
    if (then_type != else_type && then_type != Compctx::never_type &&
        else_type != Compctx::never_type) {
        if (!syntax.alternative)
            return type_mismatch(consequent->span, "if without else must produce ()",
                                 Compctx::unit, then_type);
        auto error = type_mismatch(alternative.span, "conditional branch type mismatch",
                                   then_type, else_type);
        error.notes.push_back({consequent->span, "the first branch produces " + ctx.describe_type(then_type)});
        return error;
    }
    auto type = then_type == Compctx::never_type ? else_type : then_type;
    return ctx.add(Expr{type, Conditional{*condition, *consequent, alternative}});
}

Status Elaborator::bind_exit_label(semantic::ExitTarget& target,
                                  std::optional<parser::ParsentRef> label,
                                  const semantic::LexicalScope& env) {
    if (!label)
        return std::monostate{};
    auto compent = elaborate_compent(*label, env, Access::binding_name);
    if (!compent)
        return compent.error();
    if (!std::holds_alternative<Name>(ctx[*compent]))
        return Diag{DiagId::invalid_operation, parsent[*label].span, "control label requires a name entity"};
    const auto& spelling = std::get<Name>(ctx[*compent]).spelling;
    if (spelling.empty()) {
        target.ignored = true;
        return std::monostate{};
    }
    for (auto scope = &env; scope; scope = scope->parent) {
        const auto* enclosing = scope->exit_target;
        if (enclosing && enclosing->kind == ExitKind::return_)
            break;
        if (enclosing && enclosing->comptime == target.comptime && enclosing->label &&
            std::get<Name>(ctx[*enclosing->label]).spelling == spelling)
            return Diag{DiagId::duplicate_binding, parsent[*label].span,
                        "control label '" + spelling + "' is already active"};
    }
    target.label = *compent;
    const auto& syntax = parsent[*label];
    auto retained = std::get_if<parser::Retain>(&syntax.as);
    const auto& operand = retained ? parsent[retained->operand] : syntax;
    target.label_span = operand.span;
    record(*target.label_span, *compent, OccurrenceRole::binding, {},
           std::holds_alternative<parser::Name>(operand.as));
    return std::monostate{};
}

Result<semantic::ExitTarget*> Elaborator::find_exit_label(parser::ParsentRef label,
                                                         const semantic::LexicalScope& env,
                                                         bool comptime) {
    auto subject = label;
    while (const auto* group = std::get_if<parser::Group>(&parsent[subject].as)) {
        if (!group->inner)
            break;
        subject = *group->inner;
    }
    const auto* bare = std::get_if<parser::Name>(&parsent[subject].as);
    const bool unbound = bare && !(bare->builtin ? builtins : env).resolve(bare->text);
    const auto* quoted = std::get_if<parser::Retain>(&parsent[subject].as);
    const bool literal_label = quoted && !quoted->resolve &&
        std::holds_alternative<parser::Name>(parsent[quoted->operand].as);
    auto compent = unbound
        ? Result<CompentRef>{ctx.intern_name(bare->text == "_" ? "" : bare->text, {})}
        : elaborate_compent(label, env, literal_label ? Access::raw : Access::normal);
    if (!compent)
        return compent.error();
    const auto* name = std::get_if<Name>(&ctx[*compent]);
    if (!name)
        return Diag{DiagId::invalid_operation, parsent[label].span, "control label requires a name entity"};
    if (name->spelling.empty())
        return Diag{DiagId::invalid_operation, parsent[label].span, "ignored label cannot be an exit target"};
    bool different_stage = false;
    for (auto scope = &env; scope; scope = scope->parent) {
        if (scope->defer_boundary)
            break;
        auto target = scope->exit_target;
        if (target && target->kind == ExitKind::return_)
            break;
        if (!target || !target->label)
            continue;
        if (std::get<Name>(ctx[*target->label]).spelling != name->spelling)
            continue;
        if (target->comptime != comptime) {
            different_stage = true;
            continue;
        }
        const auto& syntax = parsent[label];
        auto retained = std::get_if<parser::Retain>(&syntax.as);
        const auto& operand = retained ? parsent[retained->operand] : syntax;
        record(operand.span, *target->label, OccurrenceRole::reference, target->label_span,
               std::holds_alternative<parser::Name>(operand.as));
        return target;
    }
    if (different_stage)
        return Diag{DiagId::runtime_dependency, parsent[label].span,
                    "control label targets a different execution stage"};
    return Diag{DiagId::invalid_operation, parsent[label].span, "unknown control label '" + name->spelling + "'"};
}

Result<CompentRef> Elaborator::elaborate_exit(const parser::Exit& syntax, const semantic::LexicalScope& env,
                                              Span span) {
    auto                  kind   = syntax.kind == ExitKind::continue_ ? ExitKind::break_ : syntax.kind;
    semantic::ExitTarget* target = nullptr;
    if (syntax.label) {
        auto labeled = find_exit_label(*syntax.label, env);
        if (!labeled)
            return labeled.error();
        target = *labeled;
        if (kind == ExitKind::break_ && target->kind != ExitKind::break_)
            return Diag{DiagId::invalid_operation, span, "break and continue labels must mark a loop"};
    }
    bool reachable = true;
    for (auto scope = &env; scope; scope = scope->parent) {
        if (scope->defer_boundary && !scope->exit_target)
            break;
        reachable &= !scope->unreachable;
        if (!scope->exit_target || scope->exit_target->comptime)
            continue;
        if (syntax.label ? scope->exit_target == target : scope->exit_target->kind == kind) {
            target = scope->exit_target;
            break;
        }
        if (scope->exit_target->kind == ExitKind::return_)
            break;
        if (scope->defer_boundary)
            break;
    }
    if (!target)
        return Diag{DiagId::invalid_operation, span, "control transfer has no enclosing target"};

    EntRef result{Compctx::unit, span};
    auto expected = target->type ? target->type : target->expected;
    if (syntax.value) {
        auto value = runtime_value(*syntax.value, env, expected);
        if (!value)
            return value.error();
        result = *value;
    } else if (syntax.kind != ExitKind::continue_ && expected &&
               has_type<SumType>(ctx[*expected])) {
        auto value = inject_sum(result, *expected);
        if (!value)
            return value.error();
        result = *value;
    }

    auto type = *ctx.type_of_value(result.id);
    if (reachable && syntax.kind != ExitKind::continue_ && type != Compctx::never_type) {
        if (target->type && target->type != type)
            return Diag{DiagId::invalid_operation, result.span,
                        "control transfer result type mismatch"};
        if (!target->type)
            target->first_result = result.span;
        target->type = type;
    }
    target->used |= reachable;
    const auto transfer = syntax.kind == ExitKind::done ? target->kind : syntax.kind;
    return ctx.add(Expr{Compctx::never_type, Exit{transfer, target->id, result}});
}

Result<CompentRef> Elaborator::elaborate_while(const parser::While&   syntax,
                                               const semantic::LexicalScope& env, Span span) {
    std::optional<EntRef> condition;
    if (syntax.condition) {
        auto value = runtime_value(*syntax.condition, env);
        if (!value)
            return value.error();
        if (ctx.value_basetype(value->id) != ValueType::boolean)
            return Diag{DiagId::invalid_operation, value->span, "expected bool condition"};
        condition = *value;
    }

    EntRef alternative{Compctx::unit, span};
    if (syntax.alternative) {
        auto value = runtime_value(*syntax.alternative, env);
        if (!value)
            return value.error();
        alternative = *value;
    }
    auto                 normal_type = *ctx.type_of_value(alternative.id);
    semantic::ExitTarget target{ExitKind::break_, ExitId{next_exit++}, {}};
    if (condition && normal_type != Compctx::never_type)
        target.type = normal_type;
    if (auto status = bind_exit_label(target, syntax.label, env); !status)
        return status.error();
    semantic::LexicalScope local{&env, {}, &target};
    auto            repeated = runtime_value(syntax.body, local);
    if (!repeated)
        return repeated.error();
    auto type = target.type.value_or(Compctx::never_type);
    auto id   = target.used ? std::optional{target.id} : std::nullopt;
    return ctx.add(Expr{type, While{condition, *repeated, alternative, id}});
}
} // namespace islang
