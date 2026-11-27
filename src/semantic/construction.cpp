#include "elaborator.hpp"
#include "eval.hpp"

namespace islang {
Result<EntityId> Elaborator::force(EntityId id, SourceSpan span) {
    const auto& scope = entities.construction(id);
    if (scope.result) return *scope.result;
    if (scope.active) return Diagnostic{DiagnosticCode::invalid_operation, span, "cyclic constscope evaluation"};
    Environment captured{nullptr, scope.captures};
    Environment local{&captured};
    const auto& block = std::get<syntax::ConstBlock>((*scope.source)[scope.definition].form);
    entities.construction(id).active = true;
    auto result = construct(block.body, local, span);
    auto& completed = entities.construction(id);
    completed.active = false;
    if (result) completed.result = *result;
    return result;
}

Result<EntityId> Elaborator::construct(const syntax::Block& block, Environment& local, SourceSpan span) {
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<syntax::Import>(&item)) {
            if (auto status = import(*include, local); !status) return status.error();
            continue;
        }
        if (auto expr = std::get_if<syntax::ExpressionStatement>(&item)) {
            auto value = use(expr->value, local);
            if (!value) return value.error();
            auto result = evaluate(*value, entities);
            if (!result) return result.error();
            continue;
        }
        auto decl = std::get_if<syntax::Declaration>(&item);
        if (!decl) return Diagnostic{DiagnosticCode::invalid_operation, span, "unsupported compile-time statement"};
        auto binding = use(decl->target, local);
        if (!binding) return binding.error();
        if (decl->label) {
            if (lookup(local.bindings, decl->label->text))
                return Diagnostic{DiagnosticCode::duplicate_binding, decl->label->span, "duplicate binding"};
            local.bindings.emplace_back(decl->label->text, (*binding).id);
        }
    }
    if (block.tail) return entity(*block.tail, local);
    return Entities::unit;
}

Result<std::optional<ValueUse>> Elaborator::declaration(const syntax::Declaration& decl, Environment& env) {
    if (decl.label && lookup(env.bindings, decl.label->text))
        return Diagnostic{DiagnosticCode::duplicate_binding, decl.label->span, "duplicate binding '" + decl.label->text + "'"};
    auto target = use(decl.target, env);
    if (!target) return target.error();
    auto id = (*target).id;
    if (decl.label) env.bindings.emplace_back(decl.label->text, id);
    std::optional<ValueUse> effect;
    if (std::holds_alternative<Region>(entities[id]) && owned.insert(id).second) effect = *target;
    return effect;
}

Diagnostic Elaborator::unsupported_member(SourceSpan span) {
    return {DiagnosticCode::invalid_operation, span, "unsupported struct construction statement"};
}
}
