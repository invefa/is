#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::evaluate_concept(CompentRef id, Span span) {
    auto result = check_concept(id, span, false);
    if (!result)
        return result.error();
    return Compctx::boolean(result->satisfied);
}

Result<Elaborator::ConceptCheck> Elaborator::check_concept(CompentRef id, Span span, bool collect_members) {
    constexpr std::size_t max_concept_depth = 64;
    if (active_concepts.size() >= max_concept_depth)
        return Diag{DiagId::invalid_operation, span, "concept evaluation depth limit exceeded"};
    if (!active_concepts.insert(id).second)
        return Diag{DiagId::invalid_operation, span, "cyclic concept evaluation"};
    const auto definition = std::get<Concept>(ctx[id]);
    const auto& syntax = std::get<parser::Concept>(parsent[definition.definition].as);
    semantic::LexicalScope captured{nullptr, definition.captures};
    ConceptMembers members;
    auto result = check_requirements(syntax, captured, collect_members ? &members : nullptr);
    active_concepts.erase(id);
    if (!result)
        return result.error();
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

Result<bool> Elaborator::check_requirements(const parser::Concept& syntax, const semantic::LexicalScope& env,
                                            ConceptMembers* members) {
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
    for (std::size_t i = 0; i < syntax.requirements.size(); ++i) {
        const auto& requirement = syntax.requirements[i];
        observe(parsent[requirement.subject].span, ProbeState::checked);
        auto probe = probe_concept_operand(requirement.subject, env, ConceptProbeMode::requirement, members);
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
            if (!requirement.exact)
                return elaborate_constraint(requirement.constraint, env);
            return elaborate_compent(requirement.constraint, env);
        }();
        if (!right)
            return right.error();
        if (!requirement.exact || std::holds_alternative<Patt>(ctx[*right])) {
            auto result = matches_constraint(subject, *right, members);
            if (!result)
                return result.error();
            if (!*result)
                return fail(i + 1);
        } else if (ctx.is_type(*right) && !ctx.is_type(subject.id)) {
            if (std::holds_alternative<Region>(ctx[subject.id]) || ctx.place_of(subject.id) ||
                ctx.type_of_value(subject.id) != *right)
                return fail(i + 1);
        } else if (subject.id != *right) {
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
