#include "elaborator.hpp"
#include "compiler/source/sources.hpp"
#include "compiler/syntax/operators.hpp"
#include <algorithm>

namespace islang {
Result<Elaborator::OperatorSignature> Elaborator::operator_signature(parser::ParsentRef ref) const {
    const auto span = parsent[ref].span;
    auto term = [&](parser::ParsentRef id) -> const parser::PattTerm* {
        while (const auto* group = std::get_if<parser::Group>(&parsent[id].as)) {
            if (!group->inner)
                return nullptr;
            id = *group->inner;
        }
        return std::get_if<parser::PattTerm>(&parsent[id].as);
    };
    const auto* root = term(ref);
    const auto* operation = root && root->kind == parser::PattSyntax::expr && root->parts.size() == 1
        ? term(root->parts.front()) : nullptr;
    if (!operation || operation->kind != parser::PattSyntax::expr_operation || operation->parts.size() != 2)
        return Diag{DiagId::invalid_operation, span, "expected an overloadable operator pattern"};
    const auto& op = operation->operation;
    auto operands = operation->parts;
    if (op == "(") {
        const auto* arguments = term(operands.back());
        if (!arguments || arguments->operation != "arguments" || !arguments->gaps.empty() ||
            arguments->unordered || !arguments->fields.empty())
            return Diag{DiagId::invalid_operation, span, "call overload requires fixed positional operands"};
        operands.pop_back();
        operands.insert(operands.end(), arguments->parts.begin(), arguments->parts.end());
    } else if (op != "[" && (!parser::binary_precedence(op) ||
               op == "&&" || op == "||")) {
        return Diag{DiagId::invalid_operation, span, "expected an overloadable operator pattern"};
    }
    OperatorSignature result{op, {}};
    for (auto part : operands) {
        const auto* capture = term(part);
        const auto* constraint = capture && capture->kind == parser::PattSyntax::capture && capture->parts.size() == 1
            ? term(capture->parts.front()) : nullptr;
        const auto* wildcard = constraint && constraint->kind == parser::PattSyntax::constraint && constraint->parts.size() == 1
            ? term(constraint->parts.front()) : nullptr;
        if (!wildcard || wildcard->kind != parser::PattSyntax::any || !constraint->operand ||
            !capture->capture_exported)
            return Diag{DiagId::invalid_operation, parsent[part].span,
                        "operator operands require a type designation, not a runtime value test"};
        result.parameters.push_back({capture->name, *constraint->operand});
    }
    return result;
}

Status Elaborator::import_operators(const Bindings& entries, semantic::LexicalScope& env, Span site,
                                     Bindings* exports) {
    if (entries.empty())
        return std::monostate{};
    auto merged = env.bindings;
    auto published = exports ? *exports : Bindings{};
    auto append = [&](Bindings& bindings, const Binding& entry, std::optional<CompentRef> previous) -> Status {
        if (previous && !std::holds_alternative<Symbol>(ctx[*previous]))
            return Diag{DiagId::invalid_operation, site, "operator name conflicts with an existing binding"};
        auto combined = previous ? std::get<Symbol>(ctx[*previous]) : Symbol{};
        const auto& incoming = std::get<Symbol>(ctx[entry.target]);
        for (const auto& candidate : incoming.candidates) {
            const auto& parameters = incoming.operator_parameters.at(candidate.id);
            for (const auto& old : combined.candidates) {
                if (combined.operator_parameters.at(old.id) == parameters && old.id != candidate.id)
                    return Diag{DiagId::invalid_operation, site, "conflicting operator overload call signature",
                                Severity::error, {{old.span, "previous operator candidate"},
                                                  {candidate.span, "conflicting operator candidate"}}};
            }
            if (combined.operator_parameters.try_emplace(candidate.id, parameters).second)
                combined.candidates.push_back(candidate);
            else if (combined.operator_parameters.at(candidate.id) != parameters)
                return Diag{DiagId::invalid_operation, site,
                            "the same operator candidate is registered with different operand types"};
        }
        auto result = ctx.add(std::move(combined));
        auto binding = std::ranges::find(bindings, entry.name, &Binding::name);
        if (binding == bindings.end())
            bindings.emplace_back(entry.name, result, site);
        else
            binding->target = result;
        return std::monostate{};
    };
    for (const auto& entry : entries) {
        auto previous = lookup(merged, entry.name);
        if (!previous)
            if (const auto* found = env.resolve(entry.name))
                previous = found->target;
        if (auto status = append(merged, entry, previous); !status)
            return status;
        if (exports)
            if (auto status = append(published, entry, lookup(published, entry.name)); !status)
                return status;
    }
    env.bindings = std::move(merged);
    if (exports)
        *exports = std::move(published);
    return std::monostate{};
}

Status Elaborator::register_operator(const parser::Declaration& decl, semantic::LexicalScope& env,
                                       Space* exports) {
    const auto site = parsent[*decl.operator_pattern].span;
    auto shape = operator_signature(*decl.operator_pattern);
    if (!shape)
        return shape.error();
    if (!loading_prelude && (shape->operation == "&" || shape->operation == "|"))
        return Diag{DiagId::invalid_operation, site, "'&' and '|' have separate composition rules"};
    std::vector<CompentRef> types;
    for (const auto& operand : shape->parameters) {
        auto type = elaborate_type(operand.type, env);
        if (!type)
            return type.error();
        types.push_back(*type);
    }
    if (decl.exported) {
        const auto module = sources ? sources->containing(site).origin : 0;
        if (!std::ranges::any_of(types, [&](auto type) { return ctx.type_defined_in(type, module); }))
            return Diag{DiagId::invalid_operation, site,
                        "public operator overload requires an operand type defined in this module"};
    }
    auto value = elaborate_compent(decl.target, env);
    if (!value)
        return value.error();
    const EntRef target{*value, parsent[decl.target].span};
    const auto* fn = std::get_if<Fn>(&ctx[target.id]);
    if (!fn && !std::holds_alternative<Form>(ctx[target.id]))
        return Diag{DiagId::invalid_operation, target.span, std::holds_alternative<Symbol>(ctx[target.id])
            ? "operator registration requires one fn or fn-producing form; the named binding is a symbol"
            : "operator registration requires one fn or fn-producing form"};
    if (fn) {
        const auto& signature = type_as<FnType>(ctx[fn->signature]);
        if (signature.parameters != types || signature.tail != parser::ParameterTail::none)
            return Diag{DiagId::invalid_operation, target.span, "operator function parameters do not match its pattern"};
    }
    if (loading_prelude) {
        if (!fn || fn->stub || types.size() != 2)
            return Diag{DiagId::invalid_operation, site, "default scalar overload requires a defined binary fn"};
        if (!ctx.register_scalar_operator(shape->operation, types[0], types[1], target.id))
            return Diag{DiagId::duplicate_binding, site, "duplicate default scalar operator signature"};
        return std::monostate{};
    }
    const auto candidate = ctx.add(Symbol{{{target.id, site}}, {{target.id, std::move(types)}}});
    const Bindings entries{{shape->operation, candidate, site}};
    return import_operators(entries, env, site, decl.exported && exports ? &exports->operators : nullptr);
}

Status Elaborator::add_overload(Symbol& symbol, EntRef candidate) {
    if (!std::holds_alternative<Fn>(ctx[candidate.id]) && !std::holds_alternative<Form>(ctx[candidate.id]))
        return Diag{DiagId::invalid_operation, candidate.span, std::holds_alternative<Symbol>(ctx[candidate.id])
            ? "symbol cannot be added as a candidate; use '!' to explicitly import its candidates"
            : "symbol candidate must be a fn or form"};
    for (auto previous : symbol.candidates) {
        if (previous.id == candidate.id)
            return std::monostate{};
        const auto* lhs = std::get_if<Fn>(&ctx[previous.id]);
        const auto* rhs = std::get_if<Fn>(&ctx[candidate.id]);
        if (lhs && rhs) {
            const auto& a = type_as<FnType>(ctx[lhs->signature]);
            const auto& b = type_as<FnType>(ctx[rhs->signature]);
            if (a.parameters == b.parameters && a.tail == b.tail && a.repeated == b.repeated)
                return Diag{DiagId::invalid_operation, candidate.span, "conflicting overload call signature",
                            Severity::error, {{previous.span, "previous candidate with the same parameter types"}}};
        }
    }
    symbol.candidates.push_back(candidate);
    return std::monostate{};
}

Result<CompentRef> Elaborator::extend_overload(std::optional<CompentRef> previous,
    std::span<const EntRef> candidates, Span site) {
    // Stage the entire batch in a new symbol. Existing aliases and imports keep
    // their entities, and a conflict cannot leave a partly modified collection.
    auto symbol = previous && std::holds_alternative<Symbol>(ctx[*previous])
        ? std::get<Symbol>(ctx[*previous]) : Symbol{};
    if (previous && !std::holds_alternative<Symbol>(ctx[*previous])) {
        const auto* name = std::get_if<Name>(&ctx[*previous]);
        if (!name || name->target)
            if (auto status = add_overload(symbol, {*previous, site}); !status)
                return status.error();
    }
    for (auto candidate : candidates)
        if (auto status = add_overload(symbol, candidate); !status)
            return status.error();
    return ctx.add(std::move(symbol));
}

Result<std::vector<EntRef>> Elaborator::overload_inputs(parser::ParsentRef target,
    const semantic::LexicalScope& env) {
    auto ref = target;
    while (const auto* group = std::get_if<parser::Group>(&parsent[ref].as)) {
        if (!group->inner)
            break;
        ref = *group->inner;
    }
    if (const auto* solve = std::get_if<parser::Solve>(&parsent[ref].as)) {
        auto source = elaborate_compent(solve->operand, env, Access::raw);
        if (!source)
            return source.error();
        if (const auto* symbol = std::get_if<Symbol>(&ctx[*source]))
            return symbol->candidates;
    }
    auto candidate = resolve_compent(target, env);
    if (!candidate)
        return candidate.error();
    return std::vector{*candidate};
}

Status Elaborator::bind_overload(const parser::Declaration& decl, semantic::LexicalScope& env) {
    const auto& name = *decl.label;
    std::optional<CompentRef> previous;
    if (const auto* binding = decl.overload ? env.resolve(name.text) : find_binding(env.bindings, name.text)) {
        auto resolved = resolve_name(binding->target, name.span);
        if (!resolved)
            return resolved.error();
        previous = *resolved;
    }
    auto candidates = overload_inputs(decl.target, env);
    if (!candidates)
        return candidates.error();
    auto result = extend_overload(previous, *candidates, name.span);
    if (!result)
        return result.error();
    auto binding = decl;
    binding.constraint = parser::BindingConstraint{};
    if (trace && decl.named_callable)
        trace->named_overloads.emplace(name.span.begin, name.span.end);
    return establish_binding(binding, *result, env, false, {}, false, true);
}

bool Elaborator::has_callable_binding(const parser::Declaration& decl, const semantic::LexicalScope& env) {
    if (!decl.named_callable || !decl.label)
        return false;
    const auto* binding = find_binding(env.bindings, decl.label->text);
    if (!binding)
        return false;
    auto id = resolve_name(binding->target, decl.label->span);
    return id && (std::holds_alternative<Fn>(ctx[*id]) || std::holds_alternative<Form>(ctx[*id]) ||
                  std::holds_alternative<Symbol>(ctx[*id]));
}

void Elaborator::record_overload(Span head, CompentRef symbol, CompentRef selected, bool function,
                                std::optional<CompentRef> implementation) {
    if (!trace)
        return;
    auto& calls = trace->overload_calls[{head.begin, head.end}];
    const SemanticTrace::OverloadCall call{symbol, selected, function, implementation};
    if (std::ranges::find(calls, call) == calls.end())
        calls.push_back(call);
}

Result<CompentRef> Elaborator::select_overload(const Symbol& description,
    const semantic::LexicalScope& env, Span span,
    const std::function<Result<CompentRef>(Elaborator&, EntRef, bool)>& attempt) {
    const auto candidates = description.candidates;
    if (candidates.empty())
        return Diag{DiagId::no_applicable_overload, span, "no applicable overload"};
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
        trial.constexpr_operators = constexpr_operators;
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
        Diag error{DiagId::no_applicable_overload, span, "no applicable overload"};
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
                                     std::optional<Span> capture_origin, bool implicit_capture,
                                     bool intentional_replacement) {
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
        if (warnings && !intentional_replacement && (implicit_capture || (!decl.constraint && !unbind))) {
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
    if (syntax.operator_pattern) {
        if (auto status = register_operator(syntax, env); !status)
            return status.error();
        return std::optional<EntRef>{};
    }
    auto resolved = resolve_binding(syntax, env);
    if (!resolved)
        return resolved.error();
    const auto& decl = *resolved;
    if (decl.overload || has_callable_binding(decl, env)) {
        if (auto status = bind_overload(decl, env); !status)
            return status.error();
        return std::optional<EntRef>{};
    }
    bool constructed_region = false;
    const auto* self = retained_binding(decl, env);
    auto target = self ? Result<CompentRef>{make_retained_binding(decl, *self)}
                       : elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (!target)
        return target.error();
    auto id = *target;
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
