#include "elaborator.hpp"
#include <algorithm>

namespace islang {
Status Elaborator::prepare_concept_setup(const parser::Concept::Setup& setup,
                                         semantic::LexicalScope& local) {
    const auto& node = parsent[setup.scope];
    auto result = construct(std::get<parser::Scope>(node.as), local, node.span,
                            Construction::constscope, ConstructUse::effect);
    if (!result)
        return result.error();
    if (result->exit)
        return Diag{DiagId::invalid_operation, node.span, "concept setup cannot exit its block"};
    return std::monostate{};
}

Result<CompentRef> Elaborator::elaborate_concept(parser::ParsentRef ref, const parser::Concept& syntax,
                                                const semantic::LexicalScope& env) {
    Concept definition{ref, env.capture(), syntax.subject};
    definition.form_caller = env.capture_form_call();
    semantic::LexicalScope local{&env};
    std::shared_ptr<const Bindings> scope;
    auto prepare_operand = [&](parser::ParsentRef operand) -> std::optional<EntRef> {
        const auto& node = parsent[operand];
        const auto* name = std::get_if<parser::Name>(&node.as);
        if (name && name->text == "_")
            return {};
        if (!name && !std::holds_alternative<parser::Literal>(node.as) &&
            !std::holds_alternative<parser::StringLiteral>(node.as) &&
            !std::holds_alternative<parser::CharacterLiteral>(node.as))
            return {};
        if (name && !name->builtin) {
            const auto* binding = local.resolve(name->text);
            if (!binding || pending.contains(binding->target))
                return {};
        }
        // Resolve names now. Leave operations that can probe missing members or invoke forms
        // on the clause so the requirements still short-circuit.
        auto value = resolve_compent(operand, local);
        return value ? std::optional{*value} : std::nullopt;
    };
    for (std::size_t i = 0; i <= syntax.requirements.size(); ++i) {
        while (definition.prepared_setups < syntax.setup.size()) {
            const auto& setup = syntax.setup[definition.prepared_setups];
            if (setup.before != i)
                break;
            if (setup.subject) {
                definition.deferred_setup_scope = scope;
                return ctx.add(std::move(definition));
            }
            if (auto status = prepare_concept_setup(setup, local); !status)
                return status.error();
            scope = std::make_shared<const Bindings>(local.bindings);
            ++definition.prepared_setups;
        }
        if (i == syntax.requirements.size())
            break;
        const auto& requirement = syntax.requirements[i];
        auto left = prepare_operand(requirement.subject);
        auto right = prepare_operand(requirement.constraint);
        definition.requirements.push_back({left && right ? nullptr : scope, left, right});
    }
    if (!definition.deferred_setup_scope && std::ranges::all_of(definition.requirements, [](const auto& clause) {
            return clause.left && clause.right;
        }))
        definition.captures.clear();
    return ctx.add(std::move(definition));
}

Result<CompentRef> Elaborator::evaluate_concept(CompentRef id, Span span) {
    auto result = check_concept(id, span, false);
    if (!result)
        return result.error();
    return Compctx::boolean(result->satisfied);
}

Result<Elaborator::ConceptCheck> Elaborator::check_concept(CompentRef id, Span span, bool collect_members,
                                                          std::optional<EntRef> subject) {
    const auto definition = std::get<Concept>(ctx[id]);
    if (definition.subject && !subject)
        return Diag{DiagId::invalid_operation, span, "concept requires a subject"};
    if (definition.satisfied && !collect_members)
        return ConceptCheck{*definition.satisfied, {}};
    constexpr std::size_t max_concept_depth = 64;
    if (active_concepts.size() >= max_concept_depth)
        return Diag{DiagId::invalid_operation, span, "concept evaluation depth limit exceeded"};
    if (!active_concepts.insert(id).second)
        return Diag{DiagId::invalid_operation, span, "cyclic concept evaluation"};
    ConceptMembers members;
    auto result = [&]() -> Result<bool> {
        if (!definition.definition) {
            for (auto term : definition.conjunction) {
                if (std::holds_alternative<Patt>(ctx[term])) {
                    auto matched = matches_constraint(*subject, term);
                    if (!matched || !*matched)
                        return matched;
                } else {
                    auto checked = check_concept(term, span, collect_members, subject);
                    if (!checked)
                        return checked.error();
                    if (!checked->satisfied)
                        return false;
                    members.insert(checked->members.begin(), checked->members.end());
                }
            }
            return true;
        }
        const auto& syntax = std::get<parser::Concept>(parsent[*definition.definition].as);
        semantic::LexicalScope captured{nullptr, definition.captures};
        semantic::LexicalScope caller;
        if (definition.form_caller) {
            caller.bindings = *definition.form_caller;
            captured.form_caller = &caller;
        }
        semantic::LexicalScope local{&captured};
        if (definition.subject)
            local.bindings.emplace_back("_", subject->id, subject->span);
        return check_requirements(definition, syntax, local, collect_members ? &members : nullptr);
    }();
    active_concepts.erase(id);
    if (!result)
        return result.error();
    if (!definition.subject)
        ctx.set_concept_result(id, *result);
    if (!*result)
        members.clear();
    return ConceptCheck{*result, std::move(members)};
}

Result<Elaborator::ConceptOperand> Elaborator::probe_concept_operand(parser::ParsentRef ref,
                                                                     const semantic::LexicalScope& env,
                                                                     ConceptProbeMode mode,
                                                                     ConceptMembers* members) {
    semantic::ReferenceProbe probe{members};
    probe.allow_missing_name = mode == ConceptProbeMode::structure;
    semantic::LexicalScope local{&env};
    local.references.probe = &probe;

    auto operand = [&]() -> Result<EntRef> {
        if (mode == ConceptProbeMode::requirement)
            return resolve_compent(ref, local);
        // Structural matching needs the operand itself, including unforced constscopes.
        auto result = elaborate_compent(ref, local, Access::raw);
        if (!result)
            return result.error();
        return EntRef{*result, parsent[ref].span};
    }();
    if (operand)
        return ConceptOperand{*operand};
    const auto& error = operand.error();
    if (probe.unavailable && probe.unavailable->span.begin == error.span.begin &&
        probe.unavailable->span.end == error.span.end)
        return ConceptOperand{*probe.unavailable};
    return error;
}

Result<bool> Elaborator::check_requirements(const Concept& definition, const parser::Concept& syntax,
                                            semantic::LexicalScope& env, ConceptMembers* members) {
    const auto observe = [&](Span span, ProbeState state) {
        if (trace)
            trace->probes[{span.begin, span.end}] |= state;
    };
    auto fail = [&](std::size_t next) {
        for (; next < syntax.requirements.size(); ++next) {
            observe(parsent[syntax.requirements[next].subject].span, ProbeState::skipped);
            observe(parsent[syntax.requirements[next].constraint].span, ProbeState::skipped);
        }
        return false;
    };
    auto setup = syntax.setup.begin() + definition.prepared_setups;
    for (std::size_t i = 0; i <= syntax.requirements.size(); ++i) {
        if (i == definition.requirements.size() && definition.deferred_setup_scope)
            env.bindings.insert(env.bindings.end(), definition.deferred_setup_scope->begin(),
                                definition.deferred_setup_scope->end());
        for (; setup != syntax.setup.end() && setup->before == i; ++setup)
            if (auto status = prepare_concept_setup(*setup, env); !status)
                return status.error();
        if (i == syntax.requirements.size())
            break;
        const auto& requirement = syntax.requirements[i];
        observe(parsent[requirement.subject].span, ProbeState::checked);
        const auto* prepared = i < definition.requirements.size() ? &definition.requirements[i] : nullptr;
        semantic::LexicalScope scope{&env};
        if (prepared && prepared->scope)
            scope.bindings = *prepared->scope;
        auto probe = prepared && prepared->left ? Result<ConceptOperand>{ConceptOperand{*prepared->left}} :
            probe_concept_operand(requirement.subject, scope, ConceptProbeMode::requirement, members);
        if (!probe)
            return probe.error();
        if (const auto* unavailable = std::get_if<semantic::UnavailableReference>(&*probe)) {
            observe(unavailable->span, ProbeState::missing_member);
            observe(parsent[requirement.constraint].span, ProbeState::skipped);
            return fail(i + 1);
        }
        const auto subject = std::get<EntRef>(*probe);
        observe(parsent[requirement.constraint].span, ProbeState::checked);
        auto right = [&]() -> Result<CompentRef> {
            if (prepared && prepared->right)
                return requirement.exact ? Result<CompentRef>{prepared->right->id} :
                    as_constraint(*prepared->right);
            if (!requirement.exact)
                return elaborate_constraint(requirement.constraint, scope);
            return elaborate_compent(requirement.constraint, scope);
        }();
        if (!right)
            return right.error();
        if (!requirement.exact) {
            auto result = matches_constraint(subject, *right, members);
            if (!result)
                return result.error();
            if (!*result)
                return fail(i + 1);
        } else if (subject.id != *right) {
            const auto* lhs = std::get_if<Patt>(&ctx[subject.id]);
            const auto* rhs = std::get_if<Patt>(&ctx[*right]);
            if (!lhs || !rhs || lhs->identity != rhs->identity)
                return fail(i + 1);
        }
    }
    return true;
}

Result<bool> Elaborator::test_concept_form(CompentRef id, EntRef argument, ConceptMembers* evidence) {
    const auto form = std::get<Form>(ctx[id]);
    ConceptMembers parameter_members;
    auto accept = matches_constraint(argument, form.parameters.front(), &parameter_members);
    if (!accept || !*accept)
        return accept;
    auto result = invoke_form(form, {argument}, argument.span, &parameter_members);
    if (!result)
        return result.error();
    if (std::holds_alternative<Concept>(ctx[*result])) {
        auto checked = check_concept(*result, argument.span, evidence != nullptr);
        if (!checked)
            return checked.error();
        auto outcome = std::move(checked).value();
        if (evidence && outcome.satisfied)
            evidence->merge(outcome.members);
        return outcome.satisfied;
    }
    if (ctx.type_of_value(*result) != Compctx::bool_type)
        return Diag{DiagId::invalid_operation, argument.span, "constraint form must return a concept or comptime bool"};
    auto folded = eval_constant(read_value({*result, argument.span}));
    if (!folded)
        return folded.error();
    return *folded == Compctx::boolean(true);
}
} // namespace islang
