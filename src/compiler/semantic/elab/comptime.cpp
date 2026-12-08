#include "elaborator.hpp"
#include "compiler/source/sources.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::construct_assignment(const parser::Assignment& assignment,
    const semantic::LexicalScope& env, Span span, ConstructUse position) {
    const bool deliver = position == ConstructUse::result;
    auto value = assignment_value(assignment, env, deliver);
    if (!value)
        return value.error();
    if (!deliver) {
        auto result = eval_constant({*value, span});
        if (!result)
            return result.error();
    }
    return *value;
}

Result<Elaborator::Constructed> Elaborator::construct_expression(
    parser::ParsentRef ref, const semantic::LexicalScope& env, Construction mode, ConstructUse position) {
    const auto& node = parsent[ref];
    if (const auto* forced = std::get_if<parser::ConstExpr>(&node.as)) {
        auto operand = forced->operand;
        while (const auto* group = std::get_if<parser::Group>(&parsent[operand].as)) {
            if (!group->inner)
                break;
            operand = *group->inner;
        }
        if (const auto* loop = std::get_if<parser::While>(&parsent[operand].as))
            return construct_loop(*loop, env, node.span, position);
        if (const auto* match = std::get_if<parser::Match>(&parsent[operand].as))
            return construct_match(*match, env, node.span, position);
    }
    if (auto exit = std::get_if<parser::Exit>(&node.as); exit &&
        (exit->kind == ExitKind::done || (mode == Construction::constscope &&
         (exit->kind == ExitKind::break_ || exit->kind == ExitKind::continue_)))) {
        std::optional<ExitId> destination;
        if (exit->label) {
            auto target = find_exit_label(*exit->label, env, true);
            if (!target)
                return target.error();
            const auto expected = exit->kind == ExitKind::done ? ExitKind::done : ExitKind::break_;
            if ((*target)->kind != expected)
                return Diag{DiagId::invalid_operation, node.span, "incompatible compile-time exit target"};
            destination = (*target)->id;
        } else if (exit->kind != ExitKind::done) {
            for (auto scope = &env; scope && !scope->name_boundary; scope = scope->parent) {
                const auto* target = scope->exit_target;
                if (!target)
                    continue;
                if (target->kind == ExitKind::return_)
                    break;
                if (target->comptime && target->kind == ExitKind::break_) {
                    destination = target->id;
                    break;
                }
            }
            if (!destination)
                return Diag{DiagId::invalid_operation, node.span, "compile-time exit requires an enclosing const loop"};
        }
        if (!exit->value)
            return Constructed{ctx.intern_pack({}), ConstructionExit{destination, exit->kind}};
        auto result = construct_expression(*exit->value, env, mode, ConstructUse::result);
        if (!result || result->exit)
            return result;
        return Constructed{result->compent, ConstructionExit{destination, exit->kind}};
    }

    if (auto block = std::get_if<parser::Scope>(&node.as); block && !block->introduces_done && !block->label) {
        if (mode == Construction::form && block->demand_regions && !block->comptime_bindings) {
            const bool exits_form = std::ranges::any_of(parsent.nodes, [&](const parser::AstNode& term) {
                const auto* exit = std::get_if<parser::Exit>(&term.as);
                return exit && exit->kind == ExitKind::done &&
                    node.span.begin <= term.span.begin && term.span.end <= node.span.end;
            });
            if (!exits_form) {
                auto result = elaborate_compent(ref, env);
                if (!result)
                    return result.error();
                return Constructed{*result};
            }
        }
        semantic::LexicalScope local{&env};
        return construct(*block, local, node.span, mode, position);
    }

    if (auto group = std::get_if<parser::Group>(&node.as); group && group->inner)
        return construct_expression(*group->inner, env, mode, position);

    if (const auto* match = std::get_if<parser::Match>(&node.as);
        match && mode == Construction::constscope)
        return construct_match(*match, env, node.span, position, position == ConstructUse::result);

    // A binding takes the compent as written. Explicit const still asks elab to evaluate.
    if (position == ConstructUse::binding && !std::holds_alternative<parser::ConstScope>(node.as)) {
        auto compent = elaborate_compent(ref, env);
        if (!compent)
            return compent.error();
        return Constructed{*compent};
    }

    if (auto assign = std::get_if<parser::Assignment>(&node.as)) {
        auto value = construct_assignment(*assign, env, node.span, position);
        if (!value)
            return value.error();
        record(node.span, *value, OccurrenceRole::expression);
        return Constructed{*value};
    }

    if (const auto* branch = std::get_if<parser::Conditional>(&node.as);
        branch && mode == Construction::constscope)
        return construct_conditional(*branch, env, node.span, position);

    std::optional<CompentRef> nested_result;
    if (auto nested = std::get_if<parser::ConstScope>(&node.as)) {
        // A directly evaluated constscope shares lexical access to compile-time labels.
        semantic::LexicalScope local{&env};
        bool ignores_done = false;
        auto result = construct(nested->body, local, node.span, Construction::constscope,
                                ConstructUse::result, &ignores_done);
        if (!result || (result->exit && (result->exit->destination || ignores_done)))
            return result;
        nested_result = result->compent;
    }

    if (mode == Construction::form) {
        // A form can deliver a runtime conditional. Explicit const selects a construction branch.
        auto compent = nested_result ? Result<EntRef>{EntRef{*nested_result, node.span}}
                                     : resolve_compent(ref, env);
        if (!compent)
            return compent.error();
        if (position == ConstructUse::effect) {
            auto result = eval_constant(*compent);
            if (!result)
                return result.error();
        }
        return Constructed{compent->id};
    }

    auto resolved = [&]() -> Result<CompentRef> {
        if (nested_result)
            return *nested_result;
        const OperatorStage stage{constexpr_operators, true};
        if (auto binary = std::get_if<parser::Binary>(&node.as);
            binary && (binary->op == "==" || binary->op == "!="))
        {
            auto comparison = constexpr_comparison(*binary, env);
            if (comparison)
                record(node.span, *comparison, OccurrenceRole::expression);
            return comparison;
        }
        if (const auto* binary = std::get_if<parser::Binary>(&node.as)) {
            auto value = binary_expression(*binary, env, !trace && position == ConstructUse::condition);
            if (value)
                record(node.span, *value, OccurrenceRole::expression);
            return value;
        }
        return elaborate_compent(ref, env);
    }();
    if (!resolved)
        return resolved.error();
    const auto* retained = std::get_if<parser::Retain>(&node.as);
    if (position == ConstructUse::binding ||
        (position == ConstructUse::result && retained && retained->resolve))
        return Constructed{*resolved};
    const bool may_defer = position == ConstructUse::result &&
                           !std::holds_alternative<parser::While>(node.as);
    return complete_construction_value({*resolved, node.span}, position, may_defer);
}

Result<Elaborator::Constructed> Elaborator::construct_loop(const parser::While& loop,
    const semantic::LexicalScope& env, Span span, ConstructUse position) {
    const auto global = sources ? sources->comptime_loop_limit() : default_comptime_loop_limit;
    auto limit = global;
    if (loop.comptime_limit) {
        const auto& local = *loop.comptime_limit;
        limit = std::min(local.count, global);
        if (local.count > global && warnings && warned_loop_limits.insert(local.span.begin).second)
            warnings->push_back({DiagId::invalid_operation, local.span,
                "local compile-time loop limit " + std::to_string(local.count) +
                " exceeds global limit " + std::to_string(global) + "; using global limit",
                Severity::warning});
    }
    semantic::LexicalScope loop_scope{&env};
    semantic::ExitTarget target{ExitKind::break_, ExitId{next_exit++}, {}};
    target.comptime = true;
    if (auto status = bind_exit_label(target, loop.label, loop_scope); !status)
        return status.error();
    loop_scope.exit_target = &target;

    auto arm = [&](parser::ParsentRef ref, const semantic::LexicalScope& parent, ConstructUse use)
        -> Result<Constructed> {
        const auto& node = parsent[ref];
        if (const auto* block = std::get_if<parser::Scope>(&node.as)) {
            semantic::LexicalScope local{&parent};
            bool ignores_done = false;
            auto result = construct(*block, local, node.span, Construction::constscope, use, &ignores_done);
            if (result && result->exit && !result->exit->destination && !ignores_done)
                return Constructed{result->compent};
            return result;
        }
        return construct_expression(ref, parent, Construction::constscope, use);
    };
    for (std::size_t iteration = 0;; ++iteration) {
        if (loop.condition) {
            auto condition = construct_expression(*loop.condition, loop_scope, Construction::constscope,
                                                  ConstructUse::condition);
            if (!condition || condition->exit)
                return condition;
            if (condition->compent == Compctx::boolean(false)) {
                if (loop.alternative)
                    return arm(*loop.alternative, env, position);
                return Constructed{ctx.intern_pack({})};
            }
            if (condition->compent != Compctx::boolean(true))
                return Diag{DiagId::invalid_operation, parsent[*loop.condition].span, "expected bool condition"};
        }
        if (iteration == limit)
            return Diag{DiagId::invalid_operation, span,
                        "compile-time loop exceeded its iteration limit of " + std::to_string(limit)};
        auto result = arm(loop.body, loop_scope, ConstructUse::effect);
        if (!result)
            return result;
        if (!result->exit)
            continue;
        if (result->exit->destination != target.id)
            return result;
        if (result->exit->kind == ExitKind::break_)
            return Constructed{result->compent};
    }
}

semantic::LexicalScope& Elaborator::construction_binding_scope(
    const parser::Declaration& decl, semantic::LexicalScope& local) {
    if (!decl.binding_operator || !decl.constraint || decl.constraint->term || !decl.label ||
        decl.injected || decl.exported || !local.resolve(decl.label->text))
        return local;
    semantic::LexicalScope* owner = nullptr;
    bool in_loop = false;
    for (auto scope = static_cast<const semantic::LexicalScope*>(&local);
         scope && !scope->name_boundary; scope = scope->parent) {
        if (!owner && find_binding(scope->bindings, decl.label->text)) {
            auto active = std::ranges::find(construction_scopes, scope);
            if (active != construction_scopes.end())
                owner = *active;
            else
                return local;
        }
        const auto* target = scope->exit_target;
        if (target && target->kind == ExitKind::return_)
            break;
        in_loop |= target && target->comptime && target->kind == ExitKind::break_;
        if (in_loop && owner)
            return *owner;
    }
    return local;
}

Result<Elaborator::Constructed> Elaborator::construct_conditional(const parser::Conditional& branch,
    const semantic::LexicalScope& env, Span span, ConstructUse position) {
    auto condition = construct_expression(branch.condition, env, Construction::constscope, ConstructUse::condition);
    if (!condition || condition->exit)
        return condition;
    if (condition->compent != Compctx::boolean(true) && condition->compent != Compctx::boolean(false))
        return Diag{DiagId::invalid_operation, parsent[branch.condition].span, "expected bool condition"};

    const auto selected = condition->compent == Compctx::boolean(true)
        ? std::optional{branch.consequent} : branch.alternative;
    if (!selected)
        return Constructed{Compctx::unit};

    const auto& body = parsent[*selected];
    const auto& block = std::get<parser::Scope>(body.as);
    semantic::LexicalScope local{&env};
    auto result = construct(block, local, body.span, Construction::constscope, position);
    if (result && (!result->exit || (block.introduces_done && !result->exit->destination))) {
        record(span, result->compent, OccurrenceRole::expression);
        return Constructed{result->compent};
    }
    return result;
}

Result<Elaborator::Constructed> Elaborator::complete_construction_value(
    EntRef value, ConstructUse position, bool may_defer) {
    const auto& compent = ctx[value.id];
    if (std::holds_alternative<Concept>(compent) && position != ConstructUse::result) {
        auto result = evaluate_concept(value.id, value.span);
        if (!result)
            return result.error();
        return Constructed{*result};
    }
    if (std::holds_alternative<Scope>(compent)) {
        if (position == ConstructUse::condition)
            return Diag{DiagId::runtime_dependency, value.span,
                        "ordinary scope requires explicit const in a compile-time condition"};
        return Constructed{value.id};
    }
    const bool expression = std::holds_alternative<Expr>(compent) ||
                            (compent_shape(value.id, ctx) & aggregate_shape(Kind::construct)) ||
                            ((std::holds_alternative<UnionMember>(compent) ||
                              std::holds_alternative<ArrayIndex>(compent)) && !ctx.place_of(value.id));
    if (position == ConstructUse::result && (ctx.is_literal(value.id) || !expression))
        return Constructed{value.id};

    auto constant = evaluate_value(read_value(value));
    if (constant)
        return Constructed{*constant};

    const auto* dependency = std::get_if<RuntimeDependency>(&constant.error());
    if (!may_defer || !dependency)
        return evaluation_diagnostic(constant.error());
    if (warnings && deferred_expressions.insert(value.id).second) {
        auto warning = dependency->diagnostic();
        warning.severity = Severity::warning;
        warning.message += "; expression will execute at runtime when used";
        warnings->push_back(std::move(warning));
    }
    return Constructed{value.id};
}

void Elaborator::admit_form_regions(ConstructionFrame& frame, EntRef value) {
    auto& expansion = *frame.expansion;
    if (!expansion.falls_through || frame.regions.empty())
        return;
    const auto needed = needed_local_regions(SemTree{.tail = value}, frame.regions);
    for (auto region : frame.regions) {
        if (!needed.contains(region.id))
            continue;
        if (expansion.members) {
            if (expansion.members->space)
                expansion.members->initialization.emplace_back(region);
        } else if (adopt_region(region.id)) {
            declare_region(expansion.program, region, ctx.region_of(region.id)->initial);
        }
    }
}

Status Elaborator::emit_form_statement(ConstructionFrame& frame, EntRef value) {
    auto& expansion = *frame.expansion;
    if (expansion.members)
        return Diag{DiagId::invalid_operation, value.span,
                    "cannot inject a runtime statement into a member list"};
    const auto type = ctx.type_of_value(value.id);
    if (!type) {
        if (const auto* name = std::get_if<Name>(&ctx[value.id]); name && !name->spelling.empty())
            return Diag{DiagId::unknown_name, value.span,
                        "could not resolve injected name '" + name->spelling + "' at the form! application"};
        return Diag{DiagId::invalid_operation, value.span, "injected statement requires a runtime value"};
    }
    if (!expansion.falls_through)
        return std::monostate{};
    admit_form_regions(frame, value);
    expansion.program.statements.emplace_back(DoStmt{read_value(value)});
    expansion.falls_through = *type != Compctx::never_type;
    expansion.transfers_control |= !expansion.falls_through;
    ++expansion.statements;
    return std::monostate{};
}

Result<Elaborator::Constructed> Elaborator::execute_construction_block(const parser::Scope& block,
    ConstructionFrame& frame, Span span, ConstructUse tail_use) {
    auto& local = frame.scope;
    auto execute = [&](parser::ParsentRef ref, ConstructUse position) -> Result<Constructed> {
        if (frame.expansion && frame.expansion->ignores_done) {
            const auto& node = parsent[ref];
            if (const auto* transfer = std::get_if<parser::Exit>(&node.as)) {
                auto target = elaborate_exit(*transfer, local, node.span);
                if (!target)
                    return target.error();
                if (auto status = emit_form_statement(frame, {*target, node.span}); !status)
                    return status.error();
                return Constructed{ctx.intern_pack({}), ConstructionExit{}};
            }
        }
        return construct_expression(ref, local, frame.mode, position);
    };
    auto inject = [&](Binding binding, Span span, bool replace, bool exported,
                      bool constructed = false, bool is_static = false) -> Status {
        if (!frame.expansion)
            return Diag{DiagId::invalid_operation, span, "pub injection requires a statement application of form!"};
        auto& bindings = frame.expansion->caller.bindings;
        auto previous = std::ranges::find(bindings, binding.name, &Binding::name);
        if (frame.expansion->members && previous != bindings.end())
            return Diag{DiagId::duplicate_binding, span, "duplicate injected member '" + binding.name + "'"};
        binding.private_module = exported ? std::nullopt : frame.expansion->caller.composite_module;
        if (previous == bindings.end())
            bindings.push_back(binding);
        else if (replace)
            *previous = binding;
        else if (previous->target != binding.target)
            return Diag{DiagId::duplicate_binding, span,
                        "injected binding conflicts with '" + binding.name + "'; use ':=' to replace"};
        if (trace && std::ranges::find(frame.expansion->published, binding.name) == frame.expansion->published.end())
            frame.expansion->published.push_back(binding.name);
        if (frame.expansion->members)
            frame.expansion->members->bindings.push_back({std::move(binding), exported, constructed, is_static});
        return std::monostate{};
    };
    auto admit_injected_space = [&](const Space& exports) {
        auto& expansion = *frame.expansion;
        if (expansion.members) {
            if (expansion.members->space)
                expansion.members->initialization.insert(expansion.members->initialization.end(),
                    exports.initialization.begin(), exports.initialization.end());
        } else if (expansion.falls_through) {
            admit_space(exports, expansion.program);
        }
    };
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            if (include->injected) {
                const auto location = parsent[include->space].span;
                if (!frame.expansion)
                    return Diag{DiagId::invalid_operation, location,
                                "pub injection requires a statement application of form!"};
                Space exports;
                auto exposed = *include;
                exposed.exported = true;
                if (auto status = import(exposed, local, &exports); !status)
                    return status.error();
                for (const auto& binding : exports.exports)
                    if (auto status = inject(binding, location, false, include->exported); !status)
                        return status.error();
                admit_injected_space(exports);
                continue;
            }
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        if (auto expr = std::get_if<parser::DoStmt>(&item)) {
            if (expr->deferred)
                return Diag{DiagId::invalid_operation, parsent[expr->value].span, "defer requires a runtime scope"};
            const auto& syntax = parsent[expr->value];
            if (expr->injected) {
                if (!frame.expansion)
                    return Diag{DiagId::invalid_operation, syntax.span,
                                "pub injection requires a statement application of form!"};
                auto value = resolve_compent(expr->value, local);
                if (!value)
                    return value.error();
                if (auto status = emit_form_statement(frame, *value); !status)
                    return status.error();
                if (!frame.expansion->falls_through)
                    return Constructed{ctx.intern_pack({}), ConstructionExit{}};
                continue;
            }
            if (const auto* name = std::get_if<parser::Name>(&syntax.as);
                frame.mode == Construction::constscope && name && !name->builtin &&
                name->text != "_" && !local.resolve(name->text)) {
                const auto retained = ctx.intern_name(name->text, {});
                record(name->span, retained, OccurrenceRole::expression);
                if (warnings)
                    warnings->push_back({DiagId::invalid_operation, name->span,
                                         "unused unbound name '" + name->text + "'", Severity::warning});
                continue;
            }
            auto value = execute(expr->value, ConstructUse::effect);
            if (!value || value->exit)
                return value;
            continue;
        }
        if (auto assign = std::get_if<parser::Assignment>(&item)) {
            auto value = construct_assignment(*assign, local, assign->location, ConstructUse::effect);
            if (!value)
                return value.error();
            continue;
        }
        const auto* syntax = std::get_if<parser::Declaration>(&item);
        if (!syntax)
            return Diag{DiagId::invalid_operation, span, "unsupported compile-time statement"};
        if (syntax->operator_pattern) {
            if (auto status = register_operator(*syntax, local); !status)
                return status.error();
            continue;
        }
        if (syntax->overload || has_callable_binding(*syntax, local)) {
            auto decl = resolve_binding(*syntax, local);
            if (!decl)
                return decl.error();
            if (auto status = bind_overload(*decl, local); !status)
                return status.error();
            continue;
        }
        if (syntax->is_static && !(syntax->injected && frame.expansion))
            return Diag{DiagId::invalid_operation, parsent[syntax->target].span,
                        "static declaration requires a runtime scope or form! injection"};
        auto decl = resolve_binding(*syntax, local);
        if (!decl)
            return decl.error();
        std::optional<Compctx::RegionCreations> created;
        if (frame.mode == Construction::constscope || block.demand_regions || frame.expansion)
            created.emplace(ctx);
        const auto* retained = retained_binding(*decl, local);
        auto binding = retained ? Result<Constructed>{Constructed{make_retained_binding(*decl, *retained)}}
                                : construct_expression(decl->target, local, frame.mode, ConstructUse::binding);
        if (!binding || binding->exit)
            return binding;
        auto& binding_scope = construction_binding_scope(*decl, local);
        if (auto status = establish_binding(*decl, binding->compent, binding_scope, retained != nullptr); !status)
            return status.error();
        const bool constructed = created && created->contains(binding->compent);
        if (constructed) {
            const EntRef region{binding->compent, parsent[decl->target].span};
            frame.regions.push_back(region);
            if (warnings && frame.mode == Construction::constscope && decl->unowned_region_warning)
                frame.region_warnings.emplace_back(region, *decl->unowned_region_warning);
        }
        if (const auto* value = std::get_if<Space>(&ctx[binding->compent]))
            for (const auto& step : value->initialization)
                if (const auto* region = std::get_if<EntRef>(&step))
                    frame.regions.push_back(*region);
        if (decl->injected && decl->label && decl->label->text != "_") {
            const EntRef value{binding->compent, parsent[decl->target].span};
            if (decl->is_static) {
                if (!constructed || !ctx.region_of(value.id))
                    return Diag{DiagId::invalid_operation, value.span,
                                "static declaration requires a newly constructed region"};
                if (frame.expansion->falls_through &&
                    (!frame.expansion->members || frame.expansion->members->space))
                    if (auto status = promote_static_region(value, frame.expansion->members != nullptr); !status)
                        return status.error();
            }
            const bool replace = decl->binding_operator && decl->constraint.has_value();
            if (auto status = inject(*find_binding(local.bindings, decl->label->text), decl->label->span,
                                     replace, decl->exported, constructed, decl->is_static); !status)
                return status.error();
            if (const auto* space = std::get_if<Space>(&ctx[value.id]))
                admit_injected_space(*space);
            else
                admit_form_regions(frame, value);
        }
    }
    if (block.tail)
        return execute(*block.tail, tail_use);
    return Constructed{ctx.intern_pack({})};
}

Result<Elaborator::Constructed> Elaborator::construct(const parser::Scope& block,
    semantic::LexicalScope& local, Span span, Construction mode, ConstructUse tail_use,
    bool* ignores_done, FormExpansion* expansion) {
    semantic::ExitTarget target{ExitKind::done, ExitId{next_exit++}, {}};
    target.comptime = true;
    if (auto status = bind_exit_label(target, block.label, local); !status)
        return status.error();
    if (ignores_done)
        *ignores_done = target.ignored || !block.introduces_done;
    auto previous = local.exit_target;
    if (block.label && !target.ignored)
        local.exit_target = &target;
    ConstructionFrame frame{local, mode, {}, {}, expansion};
    construction_scopes.push_back(&local);
    auto result = execute_construction_block(block, frame, span, tail_use);
    construction_scopes.pop_back();
    local.exit_target = previous;
    if (!result)
        return result;
    auto exit = result->exit;
    if (exit && exit->destination == target.id)
        exit.reset();
    if (!frame.region_warnings.empty()) {
        const auto& delivered = ctx[result->compent];
        if (ctx.type_of_value(result->compent) || ctx.is_type(result->compent) ||
            std::holds_alternative<Pack>(delivered) || std::holds_alternative<Space>(delivered)) {
            SemTree dependencies;
            dependencies.tail = EntRef{result->compent, span};
            auto needed = needed_local_regions(dependencies, frame.regions, true);
            for (const auto& [region, keyword] : frame.region_warnings)
                if (region.id != result->compent && !needed.contains(region.id) && !region_adopted(region.id))
                    warnings->push_back({DiagId::invalid_initializer, keyword,
                        "region is not delivered by this constscope; no runtime storage or initializer",
                        Severity::warning});
        }
    }
    if (!frame.regions.empty() && !std::holds_alternative<Region>(ctx[result->compent])) {
        if (auto type = ctx.type_of_value(result->compent)) {
            SemTree program{{}, read_value({result->compent, span}), {}, *type};
            std::erase_if(frame.regions, [&](EntRef region) { return region_adopted(region.id); });
            auto needed = needed_local_regions(program, frame.regions);
            std::vector<EntRef> live;
            for (auto region = frame.regions.rbegin(); region != frame.regions.rend(); ++region)
                if (needed.contains(region->id) && adopt_region(region->id))
                    live.push_back(*region);
            for (auto region = live.rbegin(); region != live.rend(); ++region)
                declare_region(program, *region, ctx.region_of(region->id)->initial);
            if (!live.empty())
                return Constructed{ctx.add(Scope{std::move(program)}), exit};
        }
    }
    return Constructed{result->compent, exit};
}
} // namespace islang
