#include "elaborator.hpp"
#include "compiler/semantic/captures.hpp"
#include <algorithm>

namespace islang {
Result<SemTree> Elaborator::body(const parser::Scope& block, semantic::Scope& enclosing,
                                 std::vector<Diag>* diagnostics,
                                 std::optional<CompentRef> expected,
                                 std::optional<CompentRef>* scoped_compent,
                                 const std::function<Status(parser::ParsentRef, const semantic::Scope&, SemTree&)>& expand) {
    semantic::ExitTarget target{ExitKind::done, ExitId{next_exit++}, {}};
    target.expected = expected;
    if (auto status = bind_exit_label(target, block.label, enclosing); !status)
        return status.error();
    semantic::Scope      env{enclosing.parent, std::move(enclosing.bindings),
                             block.introduces_done ? &target : enclosing.exit_target,
                             enclosing.construction};
    env.probe = enclosing.probe;
    env.independent_definition = enclosing.independent_definition;
    env.guaranteed_members = enclosing.guaranteed_members;
    SemTree              scope;
    bool                 falls_through = true;
    std::vector<std::pair<EntRef, const parser::Declaration*>> deferred;
    auto elaborate_statement = [&](const parser::Statement& item, bool in_prefix) -> Status {
        if (auto decl = std::get_if<parser::Declaration>(&item)) {
            auto effect = declaration(*decl, env, in_prefix && !block.demand_regions
                ? Admission::constructed_here : Admission::unowned);
            if (!effect)
                return effect.error();
            if (*effect && falls_through) {
                if (in_prefix && block.demand_regions)
                    deferred.emplace_back(**effect, decl);
                else
                    declare_region(scope, **effect, ctx.region_of((**effect).id)->initial);
            }
        } else if (auto include = std::get_if<parser::Import>(&item)) {
            std::optional<EntRef> effect;
            if (auto status = import(*include, env, nullptr, &effect); !status)
                return status.error();
            if (effect && falls_through)
                declare_region(scope, *effect, ctx.region_of(effect->id)->initial);
        } else if (auto control = std::get_if<parser::Export>(&item)) {
            auto exported = elaborate_export(*control, env);
            if (!exported)
                return exported.error();
            native_exports.push_back(std::move(*exported));
        } else if (auto destructuring = std::get_if<parser::Destructure>(&item)) {
            SemTree discarded{};
            return destructure(*destructuring, env, falls_through ? &scope : &discarded);
        } else if (auto assign = std::get_if<parser::Assignment>(&item)) {
            SemTree discarded;
            return elaborate_assignment(*assign, env, falls_through ? scope : discarded, true);
        } else {
            const auto& expression = std::get<parser::DoStmt>(item);
            const auto ref = expression.value;
            if (expression.expand_fields && expand) {
                SemTree discarded;
                return expand(ref, env, falls_through ? scope : discarded);
            }
            const auto* scoped = std::get_if<parser::Scope>(&parsent[ref].as);
            auto operand = scoped && scoped->in_bindings ? resolve_compent(ref, env) : runtime_value(ref, env);
            if (!operand)
                return operand.error();
            if (scoped && scoped->in_bindings && !ctx.type_of_value(operand->id))
                return std::monostate{};
            if (falls_through)
                scope.statements.emplace_back(DoStmt{read_value(*operand)});
            falls_through &= ctx.type_of_value(operand->id) != Compctx::never_type;
        }
        return std::monostate{};
    };
    auto elaborate_tail = [&]() -> Status {
        auto hint = target.type ? target.type : expected;
        auto tail = hint ? runtime_value(*block.tail, env, hint) : resolve_compent(*block.tail, env);
        if (!tail)
            return tail.error();
        const auto type = ctx.type_of_value(tail->id);
        if (scoped_compent && falls_through && scope.statements.empty() && type != Compctx::never_type) {
            *scoped_compent = tail->id;
            if (!type)
                return std::monostate{};
        }
        if (!type) {
            if (scoped_compent)
                return Diag{DiagId::invalid_operation, tail->span,
                            "scoped comptime result cannot carry runtime statements"};
            return Diag{DiagId::invalid_operation, tail->span,
                        "ordinary scope must produce a runtime value; use const { ... } for an entity result"};
        }
        if (falls_through)
            scope.tail = read_value(*tail);
        return std::monostate{};
    };
    for (std::size_t i = 0; i < block.statements.size(); ++i) {
        const auto& item = block.statements[i];
        env.unreachable = !falls_through;
        const auto before = target;
        auto status = elaborate_statement(item, block.in_bindings && i < *block.in_bindings);
        if (!status) {
            if (!diagnostics)
                return status.error();
            target = before;
            if (const auto* decl = std::get_if<parser::Declaration>(&item);
                decl && decl->label && decl->label->text != "_") {
                const auto& label = *decl->label;
                auto failed = ctx.add(Name{label.text, {}});
                failed_bindings.emplace(failed, status.error());
                auto local = std::ranges::find(env.bindings, label.text, &Binding::name);
                Binding binding{label.text, failed, label.span};
                if (local == env.bindings.end())
                    env.bindings.push_back(std::move(binding));
                else
                    *local = std::move(binding);
            }
            diagnostics->push_back(status.error());
        }
    }
    if (block.tail) {
        env.unreachable = !falls_through;
        auto status = elaborate_tail();
        if (!status) {
            if (!diagnostics)
                return status.error();
            diagnostics->push_back(status.error());
        }
    }
    if (!deferred.empty()) {
        auto needed = referenced_regions(scope, ctx);
        std::vector<EntRef> live;
        for (auto entry = deferred.rbegin(); entry != deferred.rend(); ++entry) {
            const auto& [region, syntax] = *entry;
            const auto span = parsent[syntax->target].span;
            if (needed.contains(region.id)) {
                if (trace)
                    trace->used_scoped_regions.emplace(span.begin, span.end);
                live.push_back(region);
                SemTree initializer;
                initializer.tail = ctx.region_of(region.id)->initial;
                auto dependencies = referenced_regions(initializer, ctx);
                needed.merge(dependencies);
            } else {
                owned.erase(region.id);
                if (trace)
                    trace->unused_scoped_regions.emplace(span.begin, span.end);
                if (warnings && syntax->label && syntax->label->text != "_")
                    warnings->push_back({DiagId::invalid_operation, syntax->label->span,
                        "scoped region '" + syntax->label->text + "' has no runtime use" +
                        (ctx.region_of(region.id)->initial ? "; its initializer will not execute" : ""),
                        Severity::warning});
            }
        }
        if (!live.empty()) {
            SemTree declarations;
            for (auto region = live.rbegin(); region != live.rend(); ++region)
                declare_region(declarations, *region, ctx.region_of(region->id)->initial);
            scope.statements.insert(scope.statements.begin(), declarations.statements.begin(),
                                    declarations.statements.end());
            if (scoped_compent && *scoped_compent) {
                if (!scope.tail)
                    return Diag{DiagId::invalid_operation, parsent[*block.tail].span,
                                "scoped comptime result cannot carry runtime statements"};
                scoped_compent->reset();
            }
        }
    }
    auto result = falls_through ? Compctx::unit : Compctx::never_type;
    if (scope.tail)
        result = *ctx.type_of_value(scope.tail->id);
    if (target.type && result != Compctx::never_type && result != *target.type) {
        auto error = Diag{DiagId::invalid_operation,
                          scope.tail ? scope.tail->span : target.first_result.value_or(Span{}),
                          "done result type differs from the scope result"};
        if (!diagnostics)
            return error;
        diagnostics->push_back(std::move(error));
    }
    scope.result = target.type.value_or(result);
    if (target.used)
        scope.done_target = target.id;
    if (diagnostics)
        std::erase_if(env.bindings, [&](const Binding& binding) {
            return failed_bindings.contains(binding.target);
        });
    enclosing.bindings = std::move(env.bindings);
    return scope;
}

Result<CompentRef> Elaborator::elaborate_scope(const parser::Scope& block,
                                                semantic::Scope& local, Span span,
                                                bool* constructed_region) {
    if (block.comptime_bindings) {
        auto result = construct(block, local, span, Construction::constscope);
        if (!result)
            return result.error();
        if (result->exit)
            return Diag{DiagId::runtime_dependency, span,
                        "compile-time scoped binding cannot exit a runtime scope"};
        if (trace && block.in_bindings)
            trace->scoped_compents.emplace(span.begin, span.end);
        return result->compent;
    }
    std::optional<Compctx::RegionCreations> created;
    if (constructed_region && block.in_bindings)
        created.emplace(ctx);
    std::optional<CompentRef> scoped_compent;
    auto scope = body(block, local, nullptr, {}, block.in_bindings ? &scoped_compent : nullptr);
    if (!scope)
        return scope.error();
    if (scoped_compent) {
        if (trace)
            trace->scoped_compents.emplace(span.begin, span.end);
        if (created && created->contains(*scoped_compent))
            *constructed_region = true;
        return *scoped_compent;
    }
    return ctx.add(Scope{std::move(scope).value()});
}
} // namespace islang
