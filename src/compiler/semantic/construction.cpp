#include "elaborator.hpp"
#include "eval.hpp"

namespace islang {
Result<CompentRef> Elaborator::evaluate_constscope(CompentRef id, Span span) {
    const auto& scope = ctx.constscope(id);
    if (scope.result)
        return *scope.result;
    if (scope.active)
        return Diag{DiagId::invalid_operation, span, "cyclic constscope evaluation"};
    semantic::Scope captured{nullptr, scope.captures};
    semantic::Scope local{&captured};
    const auto&     block     = std::get<parser::ConstScope>((*scope.source)[scope.definition].as);
    ctx.constscope(id).active = true;
    auto result               = construct(block.body, local, span);
    // Construction can grow the entity table and invalidate the original reference.
    auto& completed  = ctx.constscope(id);
    completed.active = false;
    if (result)
        completed.result = *result;
    return result;
}

Result<CompentRef> Elaborator::construct(const parser::Scope& block, semantic::Scope& local,
                                         Span span) {
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        if (auto expr = std::get_if<parser::DoStmt>(&item)) {
            auto value = use(expr->value, local);
            if (!value)
                return value.error();
            auto result = evaluate(*value, ctx);
            if (!result)
                return result.error();
            continue;
        }
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl)
            return Diag{DiagId::invalid_operation, span, "unsupported compile-time statement"};
        auto binding = use(decl->target, local);
        if (!binding)
            return binding.error();
        if (decl->label) {
            if (lookup(local.bindings, decl->label->text))
                return Diag{DiagId::duplicate_binding, decl->label->span, "duplicate binding"};
            local.bindings.emplace_back(decl->label->text, (*binding).id);
        }
    }
    if (block.tail)
        return elaborate_compent(*block.tail, local);
    return Compctx::unit;
}

Result<std::optional<EntRef>> Elaborator::declaration(const parser::Declaration& decl,
                                                      semantic::Scope& env, Admission admission) {
    if (decl.label && lookup(env.bindings, decl.label->text))
        return Diag{DiagId::duplicate_binding, decl.label->span,
                    "duplicate binding '" + decl.label->text + "'"};
    bool constructed_region = false;
    auto target = elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (!target)
        return target.error();
    auto id = *target;
    if (decl.label)
        env.bindings.emplace_back(decl.label->text, id);
    std::optional<EntRef> effect;
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if ((constructed_region || admission == Admission::unowned) &&
        std::holds_alternative<Region>(ctx[id]) && owned.insert(id).second)
        effect = EntRef{id, parsent[decl.target].span};
    return effect;
}

Diag Elaborator::invalid_struct_statement(Span span) {
    return {DiagId::invalid_operation, span, "unsupported struct construction statement"};
}

Result<CompentRef> Elaborator::region(const parser::Let& form, const semantic::Scope& env,
                                      Span span, bool* constructed_region) {
    std::optional<CompentRef> type;
    if (form.type) {
        auto declared = elaborate_type(*form.type, env);
        if (!declared)
            return declared.error();
        type = *declared;
    }
    std::optional<EntRef> initializer;
    if (form.initial) {
        auto initial = use(*form.initial, env);
        if (!initial)
            return initial.error();
        auto kind = ctx.value_type(initial->id);
        if ((kind != ValueType::boolean && kind != ValueType::i32) ||
            (type && ctx.value_type_of(*type) != kind))
            return Diag{DiagId::invalid_initializer, (*initial).span,
                        "incompatible region initializer"};
        type        = kind == ValueType::boolean ? Compctx::bool_type : Compctx::i32_type;
        initializer = as_value(*initial);
    }
    if (!type)
        return Diag{DiagId::expected_type, span, "region requires a type or initializer"};
    if (constructed_region)
        *constructed_region = true;
    return ctx.add(Region{*type, form.mut, initializer});
}
} // namespace islang
