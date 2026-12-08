#include "elaborator.hpp"
#include <algorithm>

namespace islang {
Status Elaborator::add_overload(CompentRef symbol, EntRef candidate) {
    if (!std::holds_alternative<Fn>(ctx[candidate.id]) && !std::holds_alternative<Form>(ctx[candidate.id]))
        return Diag{DiagId::invalid_operation, candidate.span, "symbol candidate must be a fn or form"};
    if (std::ranges::find(std::get<Symbol>(ctx[symbol]).candidates, candidate.id, &EntRef::id) ==
        std::get<Symbol>(ctx[symbol]).candidates.end())
        ctx.add_candidate(symbol, candidate);
    return std::monostate{};
}

Result<CompentRef> Elaborator::select_overload(const Symbol& description,
    const semantic::LexicalScope& env, Span span,
    const std::function<Result<CompentRef>(Elaborator&, EntRef, bool)>& attempt) {
    const auto candidates = description.candidates;
    std::vector<EntRef> matches;
    std::optional<Diag> failure;

    // Elaboration of an argument or a higher-order form may instantiate other
    // entities. Keep those instantiations out of the production context until
    // a candidate has been selected. Restore state reached through borrowed scopes.
    std::map<semantic::ExitTarget*, semantic::ExitTarget> exits;
    std::map<semantic::ReferenceProbe*, semantic::ReferenceProbe> probes;
    std::map<ConceptMembers*, ConceptMembers> evidence;
    std::map<std::vector<EntRef>*, std::vector<EntRef>> regions;
    std::set<const semantic::LexicalScope*> visited;
    auto remember = [&](auto&& self, const semantic::LexicalScope* scope) -> void {
        if (!scope || !visited.insert(scope).second)
            return;
        if (scope->exit_target)
            exits.try_emplace(scope->exit_target, *scope->exit_target);
        if (auto* probe = scope->references.probe) {
            probes.try_emplace(probe, *probe);
            if (probe->members)
                evidence.try_emplace(probe->members, *probe->members);
        }
        self(self, scope->parent);
        self(self, scope->form_caller);
    };
    remember(remember, &env);
    for (const auto& [id, item] : pending) {
        remember(remember, item.environment);
        if (item.regions)
            regions.try_emplace(item.regions, *item.regions);
    }
    for (const auto& [id, item] : pending_fns)
        remember(remember, &item.environment);

    const auto parsed_count = fragments ? fragments->nodes.size() : 0;
    for (auto candidate : candidates) {
        auto trial_ctx = ctx;
        std::vector<FnExport> trial_exports;
        Elaborator trial(source, trial_ctx, nullptr, sources, builtins, nullptr, trial_exports, fragments);
        trial.modules = modules;
        trial.active_modules = active_modules;
        trial.adopted_regions = adopted_regions;
        trial.pending_static_regions = pending_static_regions;
        trial.space_owned_regions = space_owned_regions;
        trial.admitted_space_setups = admitted_space_setups;
        trial.deferred_expressions = deferred_expressions;
        trial.next_exit = next_exit;
        trial.form_depth = form_depth;
        trial.form_definitions = form_definitions;
        trial.redirected_scopes = redirected_scopes;
        trial.pattern_subject_site = pattern_subject_site;
        trial.pending = pending;
        trial.failed_bindings = failed_bindings;
        trial.pending_fns = pending_fns;
        trial.inferring_fns = inferring_fns;
        trial.active_concepts = active_concepts;
        auto result = attempt(trial, candidate, true);
        if (fragments)
            while (fragments->nodes.size() > parsed_count)
                fragments->nodes.pop_back();
        for (const auto& [target, original] : exits)
            *target = original;
        for (const auto& [probe, original] : probes)
            *probe = original;
        for (const auto& [members, original] : evidence)
            *members = original;
        for (const auto& [list, original] : regions)
            *list = original;
        if (result)
            matches.push_back(candidate);
        else if (!failure)
            failure = result.error();
    }
    // Compare only implications that are known from the designations. For
    // arbitrary concepts and patterns, applicability does not imply specificity.
    const auto narrower = [&](CompentRef left, CompentRef right) {
        const auto* a = std::get_if<Form>(&ctx[left]);
        const auto* b = std::get_if<Form>(&ctx[right]);
        if (!a || !b || a->parameters.size() != b->parameters.size() || a->tail != b->tail ||
            a->repeated != b->repeated || a->external != b->external)
            return false;
        bool strict = false;
        for (std::size_t i = 0; i < a->parameters.size(); ++i) {
            const auto actual = a->parameters[i], other = b->parameters[i];
            if (actual == other)
                continue;
            const auto* exact = std::get_if<Patt>(&ctx[actual]);
            if (!exact || exact->op != PattOp::exact || !exact->operand || !ctx.is_type(other) ||
                ctx.type_of_value(*exact->operand) != other)
                return false;
            strict = true;
        }
        return strict;
    };
    const auto applicable = matches;
    std::erase_if(matches, [&](EntRef candidate) {
        return std::ranges::any_of(applicable, [&](EntRef other) {
            return narrower(other.id, candidate.id);
        });
    });
    if (matches.size() == 1)
        return attempt(*this, matches.front(), false);
    if (matches.empty()) {
        Diag error{DiagId::invalid_operation, span, "no applicable overload"};
        if (failure)
            error.notes.push_back({failure->span, failure->message});
        return error;
    }
    Diag error{DiagId::invalid_operation, span, "ambiguous overload"};
    for (auto candidate : matches)
        error.notes.push_back({candidate.span, "applicable candidate"});
    return error;
}

Result<parser::Declaration> Elaborator::resolve_binding(const parser::Declaration& decl,
                                                        const semantic::LexicalScope& env) {
    if (!decl.computed_name)
        return decl;
    auto computed = elaborate_compent(*decl.computed_name, env, Access::binding_name);
    if (!computed)
        return computed.error();
    const auto span = parsent[*decl.computed_name].span;
    const auto* name = std::get_if<Name>(&ctx[*computed]);
    if (!name || name->spelling.empty() || name->spelling == "_")
        return Diag{DiagId::invalid_operation, span, "computed binding requires a nonempty name"};
    auto binding = decl;
    binding.label = parser::Name{name->spelling, name->origin.value_or(span)};
    return binding;
}

Status Elaborator::establish_binding(const parser::Declaration& decl, CompentRef target,
                                     semantic::LexicalScope& env, bool unbind,
                                     std::optional<Span> capture_origin, bool implicit_capture) {
    if (auto status = check_constraint(decl.constraint, target, env); !status)
        return status.error();
    if (!decl.label)
        return std::monostate{};
    if (decl.expand_members && decl.label->text == "_") {
        // Preserve the backing field's access for positional construction.
        env.bindings.emplace_back("", target, std::nullopt, std::nullopt, false,
                                  decl.exported ? std::nullopt : env.composite_module);
        return std::monostate{};
    }
    const auto& name = *decl.label;
    auto previous = std::ranges::find(env.bindings, name.text, &Binding::name);
    Binding binding{name.text, target, name.span, unbind ? std::optional{target} : std::nullopt,
                    decl.computed_name.has_value(),
                    decl.exported ? std::nullopt : env.composite_module};
    if (previous == env.bindings.end()) {
        env.bindings.push_back(std::move(binding));
    } else {
        if (warnings && (implicit_capture || (!decl.constraint && !unbind))) {
            Diag warning{DiagId::duplicate_binding, name.span, implicit_capture
                ? "pattern capture replaces binding '" + name.text + "' in this scope"
                : "replacing binding '" + name.text + "' in this scope (use ':=' to acknowledge)",
                Severity::warning};
            if (capture_origin)
                warning.notes.push_back({*capture_origin, "capture declared here"});
            warnings->push_back(std::move(warning));
        }
        *previous = std::move(binding);
    }
    if (!implicit_capture)
        record(name.span, target, OccurrenceRole::binding);
    return std::monostate{};
}

CompentRef Elaborator::make_retained_binding(const parser::Declaration& decl, const parser::Name& source_name) {
    const auto id = ctx.add(Name{decl.label->text, {}, decl.label->span});
    if (source_name.text != "_")
        ctx.bind_name(id, id);
    record(source_name.span, id, OccurrenceRole::reference, decl.label->span);
    return id;
}

Result<std::optional<EntRef>> Elaborator::declaration(const parser::Declaration& syntax,
                                                      semantic::LexicalScope& env, Admission admission) {
    auto resolved = resolve_binding(syntax, env);
    if (!resolved)
        return resolved.error();
    const auto& decl = *resolved;
    bool constructed_region = false;
    const auto* self = retained_binding(decl, env);
    auto target = self ? Result<CompentRef>{make_retained_binding(decl, *self)}
                       : elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (!target)
        return target.error();
    auto id = *target;
    if (decl.overload) {
        const auto& name = *decl.label;
        if (const auto* binding = env.resolve(name.text)) {
            auto resolved = resolve_name(binding->target, name.span);
            if (!resolved)
                return resolved.error();
            if (!std::holds_alternative<Symbol>(ctx[*resolved]))
                return Diag{DiagId::invalid_operation, name.span, "overload binding requires an unbound name or symbol"};
            id = *resolved;
        } else {
            id = ctx.add(Symbol{});
        }
        if (auto status = add_overload(id, {*target, parsent[decl.target].span}); !status)
            return status.error();
        if (!lookup(env.bindings, name.text))
            if (auto status = establish_binding(decl, id, env); !status)
                return status.error();
        record(name.span, id, OccurrenceRole::binding);
        return std::optional<EntRef>{};
    }
    if (auto status = establish_binding(decl, id, env, self != nullptr); !status)
        return status.error();
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if ((constructed_region || admission == Admission::unowned) && adopt_region(id)) {
        const EntRef region{id, parsent[decl.target].span};
        if (decl.is_static && admission == Admission::unowned)
            if (auto status = promote_static_region(region); !status)
                return status.error();
        return std::optional{region};
    }
    if (admission == Admission::unowned && std::holds_alternative<Space>(ctx[id]))
        return std::optional{EntRef{id, parsent[decl.target].span}};
    return std::optional<EntRef>{};
}
} // namespace islang
