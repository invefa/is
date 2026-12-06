#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_constscope(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                                     Access access) {
    const auto span = parsent[ref].span;
    auto id = ctx.add(ConstScope{source, ref, env.capture(), {}, false, env.capture_form_call()});
    record(span, id, OccurrenceRole::definition);
    return access == Access::raw ? Result<CompentRef>{id} : force_constscope(id, span);
}

Result<CompentRef> Elaborator::force_constscope(CompentRef id, Span span) {
    const auto& scope = ctx.constscope(id);
    if (scope.result)
        return *scope.result;
    if (scope.active)
        return Diag{DiagId::invalid_operation, span, "cyclic constscope evaluation"};
    semantic::LexicalScope captured{nullptr, scope.captures};
    semantic::LexicalScope caller;
    if (scope.form_caller) {
        caller.bindings = *scope.form_caller;
        captured.form_caller = &caller;
    }
    semantic::LexicalScope local{&captured};
    const auto& definition = (*scope.source)[scope.definition];
    const auto& block = std::get<parser::ConstScope>(definition.as);
    ctx.constscope(id).active = true;
    bool ignores_done = false;
    auto result = construct(block.body, local, definition.span, Construction::constscope,
                            ConstructUse::result, &ignores_done);
    // Construction can grow the entity table and invalidate the original reference.
    auto& completed  = ctx.constscope(id);
    completed.active = false;
    if (!result)
        return result.error();
    if (result->exit && ignores_done)
        return Diag{DiagId::invalid_operation, span, "done has no enclosing compile-time scope"};
    completed.result = result->compent;
    return result->compent;
}
} // namespace islang
