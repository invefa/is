#include "elaborator.hpp"
#include "eval.hpp"

namespace islang {
Result<EntityId> Elaborator::force(EntityId id, SourceSpan span) {
    const auto& scope = entities.construction(id);
    if (scope.result)
        return *scope.result;
    if (scope.active)
        return Diagnostic{DiagnosticCode::invalid_operation, span, "cyclic constscope evaluation"};
    Environment captured{nullptr, scope.captures};
    Environment local{&captured};
    const auto& block = std::get<syntax::ConstBlock>((*scope.source)[scope.definition].form);
    entities.construction(id).active = true;
    auto result                      = construct(block.body, local, span);
    // Construction can grow the entity table and invalidate the original reference.
    auto& completed  = entities.construction(id);
    completed.active = false;
    if (result)
        completed.result = *result;
    return result;
}

Result<EntityId> Elaborator::construct(const syntax::Block& block, Environment& local,
                                       SourceSpan span) {
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<syntax::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        if (auto expr = std::get_if<syntax::ExpressionStatement>(&item)) {
            auto value = use(expr->value, local);
            if (!value)
                return value.error();
            auto result = evaluate(*value, entities);
            if (!result)
                return result.error();
            continue;
        }
        auto decl = std::get_if<syntax::Declaration>(&item);
        if (!decl)
            return Diagnostic{DiagnosticCode::invalid_operation, span,
                              "unsupported compile-time statement"};
        auto binding = use(decl->target, local);
        if (!binding)
            return binding.error();
        if (decl->label) {
            if (lookup(local.bindings, decl->label->text))
                return Diagnostic{DiagnosticCode::duplicate_binding, decl->label->span,
                                  "duplicate binding"};
            local.bindings.emplace_back(decl->label->text, (*binding).id);
        }
    }
    if (block.tail)
        return entity(*block.tail, local);
    return Entities::unit;
}

Result<std::optional<ValueUse>> Elaborator::declaration(const syntax::Declaration& decl,
                                                        Environment& env, Admission admission) {
    if (decl.label && lookup(env.bindings, decl.label->text))
        return Diagnostic{DiagnosticCode::duplicate_binding, decl.label->span,
                          "duplicate binding '" + decl.label->text + "'"};
    bool constructed_region = false;
    auto target             = entity(decl.target, env, Access::normal, &constructed_region);
    if (!target)
        return target.error();
    auto id = *target;
    if (decl.label)
        env.bindings.emplace_back(decl.label->text, id);
    std::optional<ValueUse> effect;
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if ((constructed_region || admission == Admission::unowned) &&
        std::holds_alternative<Region>(entities[id]) && owned.insert(id).second)
        effect = ValueUse{id, tree[decl.target].span};
    return effect;
}

Diagnostic Elaborator::unsupported_member(SourceSpan span) {
    return {DiagnosticCode::invalid_operation, span, "unsupported struct construction statement"};
}

Result<EntityId> Elaborator::region(const syntax::Let& form, const Environment& env,
                                    SourceSpan span, bool* constructed_region) {
    std::optional<EntityId> type;
    if (form.type) {
        auto declared = type_of_form(*form.type, env);
        if (!declared)
            return declared.error();
        type = *declared;
    }
    std::optional<ValueUse> initializer;
    if (form.initial) {
        auto initial = use(*form.initial, env);
        if (!initial)
            return initial.error();
        auto kind = entities.value_kind(initial->id);
        if ((kind != ValueKind::boolean && kind != ValueKind::i32) ||
            (type && Entities::kind_of_type(*type) != kind))
            return Diagnostic{DiagnosticCode::invalid_initializer, (*initial).span,
                              "incompatible region initializer"};
        type        = kind == ValueKind::boolean ? Entities::bool_type : Entities::i32_type;
        initializer = as_value(*initial);
    }
    if (!type)
        return Diagnostic{DiagnosticCode::expected_type, span,
                          "region requires a type or initializer"};
    if (constructed_region)
        *constructed_region = true;
    return entities.add(Region{*type, form.mut, initializer});
}
} // namespace islang
