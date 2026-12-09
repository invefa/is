#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <algorithm>
#include <array>

namespace islang {
namespace {
Result<CompentRef> comptime_assert(EntRef condition, Span call, Compctx& ctx,
                                        Evaluations* trace) {
    if (ctx.value_basetype(condition.id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, condition.span, "assert_const requires bool"};
    auto result = evaluate(condition, ctx, trace);
    if (!result)
        return evaluation_diagnostic(result.error());
    if (*result == Compctx::boolean(false))
        return Diag{DiagId::invalid_operation, call, "assertion failed"};
    return Compctx::unit;
}
} // namespace

std::optional<CompentRef> Elaborator::infer_form_result(const parser::Form& syntax, const Form& form,
                                                      parser::ParsentRef result) const {
    const auto& node = parsent[result].as;
    if (std::holds_alternative<parser::PattExpression>(node))
        return builtin_kind(ctx, builtins, Kind::pattern);
    if (std::holds_alternative<parser::Concept>(node))
        return builtin_kind(ctx, builtins, Kind::concept_);
    if (auto group = std::get_if<parser::Group>(&node))
        return group->inner ? infer_form_result(syntax, form, *group->inner) : builtin_kind(ctx, builtins, Kind::literal);
    if (auto name = std::get_if<parser::Name>(&node)) {
        for (std::size_t i = 0; i < syntax.parameters.size(); ++i) {
            if (syntax.parameters[i].name.text != name->text || name->text == "_")
                continue;
            if (syntax.parameters[i].tail == parser::ParameterTail::repeat)
                return builtin_kind(ctx, builtins, Kind::pack);
            auto declared = form.parameters[i];
            if (const auto* patt = std::get_if<Patt>(&ctx[declared]); patt && patt->lexical)
                return builtin_kind(ctx, builtins, Kind::space);
            auto kind = constraint_kind(declared, ctx);
            if (kind && (*kind == Kind::name || *kind == Kind::constscope))
                return {};
            return declared;
        }
    }
    if (std::holds_alternative<parser::Literal>(node) ||
        std::holds_alternative<parser::StringLiteral>(node))
        return builtin_kind(ctx, builtins, Kind::literal);
    if (auto tuple = std::get_if<parser::Tuple>(&node); tuple && tuple->pack)
        return builtin_kind(ctx, builtins, Kind::pack);
    if (std::holds_alternative<parser::Type>(node)) return builtin_kind(ctx, builtins, Kind::type);
    if (std::holds_alternative<parser::Struct>(node)) return builtin_kind(ctx, builtins, Kind::structure);
    if (std::holds_alternative<parser::Enum>(node)) return builtin_kind(ctx, builtins, Kind::enumeration);
    if (std::holds_alternative<parser::Union>(node)) return builtin_kind(ctx, builtins, Kind::union_);
    if (std::holds_alternative<parser::Space>(node)) return builtin_kind(ctx, builtins, Kind::space);
    if (std::holds_alternative<parser::Let>(node)) return builtin_kind(ctx, builtins, Kind::region);
    if (std::holds_alternative<parser::FnFromProto>(node)) return builtin_kind(ctx, builtins, Kind::fn);
    if (std::holds_alternative<parser::Form>(node)) return builtin_kind(ctx, builtins, Kind::form);
    if (auto fn = std::get_if<parser::Fn>(&node)) {
        if (fn->body)
            return builtin_kind(ctx, builtins, Kind::fn);
        for (const auto& param : fn->parameters)
            if (param.name)
                return builtin_kind(ctx, builtins, Kind::fnproto);
        return builtin_kind(ctx, builtins, Kind::fntype);
    }
    if (auto constant = std::get_if<parser::ConstExpr>(&node)) {
        auto operand = constant->operand;
        while (const auto* group = std::get_if<parser::Group>(&parsent[operand].as)) {
            if (!group->inner)
                return builtin_kind(ctx, builtins, Kind::literal);
            operand = *group->inner;
        }
        if (std::holds_alternative<parser::Binary>(parsent[operand].as) ||
            std::holds_alternative<parser::Unary>(parsent[operand].as) ||
            std::holds_alternative<parser::LogicalNot>(parsent[operand].as))
            return builtin_kind(ctx, builtins, Kind::literal);
        auto inferred = infer_form_result(syntax, form, operand);
        if (inferred == builtin_kind(ctx, builtins, Kind::literal))
            return inferred;
    }
    return {};
}

Result<CompentRef> Elaborator::elaborate_form(parser::ParsentRef ref,
                                            const semantic::LexicalScope& env) {
    const auto& definition = std::get<parser::Form>(parsent[ref].as);
    Form form{{}, {}, FormBody{source, ref, env.capture(), env.capture_form_call()}};
    auto designation = [&](parser::ParsentRef term) -> Result<CompentRef> {
        auto ref = term;
        while (const auto* group = std::get_if<parser::Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        if (const auto* identifier = std::get_if<parser::Name>(&parsent[ref].as);
            identifier && !identifier->builtin && identifier->text != "_") {
            for (std::size_t i = 0; i < definition.parameters.size(); ++i)
                if (definition.parameters[i].name.text == identifier->text) {
                    if (definition.parameters[i].tail == parser::ParameterTail::rest ||
                        (i >= form.parameters.size() && !definition.parameters[i].inferred))
                        break;
                    auto reference = ctx.add(ParameterReference{i, identifier->text});
                    record(identifier->span, reference, OccurrenceRole::reference,
                           definition.parameters[i].name.span);
                    return reference;
                }
        }
        return elaborate_constraint(term, env);
    };
    std::set<std::string_view> names;
    for (const auto& parameter : definition.parameters) {
        if (parameter.tail != parser::ParameterTail::none) {
            if (form.tail != parser::ParameterTail::none)
                return Diag{DiagId::invalid_operation, parameter.name.span,
                            "only one variadic parameter is allowed per form group"};
            form.tail = parameter.tail;
            if (parameter.tail == parser::ParameterTail::rest)
                break;
            form.repeated = form.parameters.size();
        }
        if (parameter.external)
            form.external.push_back(form.parameters.size());
        if (parameter.inferred)
            form.inferred.push_back(form.parameters.size());
        if (parameter.name.text != "_" && !names.insert(parameter.name.text).second)
            return Diag{DiagId::duplicate_binding, parameter.name.span, "duplicate form parameter"};
        auto kind = designation(parameter.constraint);
        if (!kind)
            return kind.error();
        form.parameters.push_back(*kind);
        form.defaults.emplace_back();
        if (parameter.initial) {
            auto initial = resolve_compent(*parameter.initial, env);
            if (!initial)
                return initial.error();
            auto id = initial->id;
            if (ctx.type_of_value(id) && !std::holds_alternative<Fn>(ctx[id])) {
                auto constant = eval_constant(*initial);
                if (!constant)
                    return constant.error();
                id = *constant;
            }
            form.defaults.back() = id;
        }
    }
    if (definition.result) {
        auto kind = designation(*definition.result);
        if (!kind)
            return kind.error();
        form.result = *kind;
    }
    if (!form.result) {
        if (auto result = std::get_if<parser::ParsentRef>(&definition.body))
            form.result = infer_form_result(definition, form, *result);
        else if (!std::get<parser::Scope>(definition.body).tail) {
            const auto extent = parsent[ref].span;
            const bool delivers = std::ranges::any_of(parsent.nodes, [&](const auto& node) {
                const auto* exit = std::get_if<parser::Exit>(&node.as);
                return exit && exit->kind == ExitKind::done && exit->value &&
                    extent.begin <= node.span.begin && node.span.end <= extent.end;
            });
            if (!delivers)
                form.result = ctx.add(Patt{PattOp::pack});
        }
    }
    return ctx.add(std::move(form));
}

Result<CompentRef> Elaborator::run_form(const FormBody& body,
                                       const std::vector<EntRef>& arguments, Span span,
                                       const ConceptMembers* evidence,
                                       const semantic::LexicalScope* caller, FormExpansion* expansion) {
    const auto& definition = std::get<parser::Form>((*body.source)[body.definition].as);
    if (trace)
        form_definitions.push_back((*body.source)[body.definition].span);
    semantic::LexicalScope captured{caller, body.captures};
    captured.name_boundary = true;
    semantic::LexicalScope retained_caller;
    if (definition.expanding)
        captured.form_caller = caller;
    else if (body.form_caller) {
        retained_caller.bindings = *body.form_caller;
        captured.form_caller = &retained_caller;
    }
    captured.references.definition_boundary = true;
    semantic::LexicalScope local{&captured};
    local.references.guaranteed_members = evidence;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto& parameter = definition.parameters[i].name;
        if (parameter.text != "_") {
            local.bindings.emplace_back(parameter.text, arguments[i].id, parameter.span);
            record(parameter.span, arguments[i].id, OccurrenceRole::parameter);
        }
    }

    auto result = [&]() -> Result<CompentRef> {
        parser::Scope expression_body;
        const auto* block = std::get_if<parser::Scope>(&definition.body);
        if (!block) {
            expression_body.tail = std::get<parser::ParsentRef>(definition.body);
            block = &expression_body;
        }
        if (definition.expanding && !block->introduces_done && !expansion)
            return Diag{DiagId::invalid_operation, span, "form! control injection requires a statement application"};
        if (definition.expanding && block->introduces_done)
            captured.parent = nullptr;
        if (expansion)
            expansion->ignores_done = !block->introduces_done;
        auto constructed = construct(*block, local, span, Construction::form, ConstructUse::result,
                                     nullptr, expansion);
        if (!constructed)
            return constructed.error();
        if (constructed->exit && !block->introduces_done && (!expansion || expansion->falls_through))
            return Diag{DiagId::invalid_operation, span, "done has no enclosing compile-time scope"};
        return constructed->compent;
    }();
    if (trace)
        form_definitions.pop_back();
    return result;
}

std::optional<parser::ParsentRef> Elaborator::expanding_statement(parser::ParsentRef ref) const {
    while (const auto* group = std::get_if<parser::Group>(&parsent[ref].as)) {
        if (!group->inner)
            return {};
        ref = *group->inner;
    }
    const auto* application = std::get_if<parser::FormApplication>(&parsent[ref].as);
    return application && application->explicit_expansion ? std::optional{ref} : std::nullopt;
}

Result<Elaborator::FormMembers> Elaborator::expand_form_members(parser::ParsentRef ref,
    semantic::LexicalScope& env, bool space) {
    FormMembers members{space};
    auto caller = env;
    SemTree program;
    FormExpansion expansion{.caller = caller, .program = program, .members = &members};
    const auto& node = parsent[ref];
    auto result = apply_form(std::get<parser::FormApplication>(node.as), caller, node.span,
                             nullptr, {}, &expansion);
    if (!result)
        return result.error();
    if (ctx.type_of_value(*result))
        return Diag{DiagId::invalid_operation, node.span,
                    "form! statement in a member list requires a compile-time result"};
    env.bindings = std::move(caller.bindings);
    return members;
}

Result<CompentRef> Elaborator::apply_form(const parser::FormApplication& application,
                                         const semantic::LexicalScope& env, Span span,
                                         bool* constructed_region, std::optional<CompentRef> known_callee,
                                         FormExpansion* expansion, bool check_only) {
    std::optional<Compctx::RegionCreations> created;
    if (constructed_region)
        created.emplace(ctx);
    if (!known_callee && !expansion) {
        std::vector<std::pair<const parser::FormApplication*, Span>> groups{{&application, span}};
        auto head = application.callee;
        while (const auto* inner = std::get_if<parser::FormApplication>(&parsent[head].as)) {
            groups.emplace_back(inner, parsent[head].span);
            head = inner->callee;
        }
        if (groups.size() > 1) {
            auto root = resolve_compent(head, env);
            if (!root)
                return root.error();
            auto apply_groups = [&](Elaborator& elab, CompentRef id, bool checking) -> Result<CompentRef> {
                for (auto it = groups.rbegin(); it != groups.rend(); ++it) {
                    const bool last = std::next(it) == groups.rend();
                    auto result = elab.apply_form(*it->first, env, it->second,
                        nullptr, id, nullptr,
                        last && (checking || check_only));
                    if (!result)
                        return result.error();
                    id = *result;
                }
                return id;
            };
            auto forwarded = [&]() -> Result<CompentRef> {
                if (const auto* symbol = std::get_if<Symbol>(&ctx[root->id]))
                    return select_overload(*symbol, env, span, [&](Elaborator& elab, EntRef candidate, bool checking) {
                        auto result = apply_groups(elab, candidate.id, checking);
                        if (result && !checking && !check_only) {
                            auto site = parsent[head].span;
                            if (const auto* path = std::get_if<parser::Path>(&parsent[head].as))
                                site = path->names.back().span;
                            elab.record_overload(site, root->id, candidate.id, false);
                        }
                        return result;
                    });
                return apply_groups(*this, root->id, false);
            }();
            if (forwarded && created && created->contains(*forwarded))
                *constructed_region = true;
            return forwarded;
        }
    }
    auto callee = known_callee ? Result<EntRef>{EntRef{*known_callee, parsent[application.callee].span}}
                              : resolve_compent(application.callee, env);
    if (!callee)
        return callee.error();
    if (const auto* symbol = std::get_if<Symbol>(&ctx[callee->id])) {
        if (expansion)
            return Diag{DiagId::invalid_operation, span, "expanding form cannot be dispatched through a symbol"};
        return select_overload(*symbol, env, span, [&](Elaborator& elab, EntRef candidate, bool checking) {
            if (!std::holds_alternative<Form>(elab.ctx[candidate.id]))
                return Result<CompentRef>{Diag{DiagId::invalid_operation, candidate.span, "expected form candidate"}};
            auto result = elab.apply_form(application, env, span, checking ? nullptr : constructed_region,
                                          candidate.id, nullptr, check_only || checking);
            if (result && !checking && !check_only) {
                auto head = parsent[application.callee].span;
                if (const auto* path = std::get_if<parser::Path>(&parsent[application.callee].as))
                    head = path->names.back().span;
                elab.record_overload(head, callee->id, candidate.id, false);
            }
            return result;
        });
    }
    auto target = std::get_if<Form>(&ctx[callee->id]);
    if (!target)
        return Diag{DiagId::invalid_operation, span, "form application requires a form"};
    const auto* defined = std::get_if<FormBody>(&target->body);
    const bool expanding = defined && std::get<parser::Form>((*defined->source)[defined->definition].as).expanding;
    if (application.explicit_expansion && !expanding)
        return Diag{DiagId::invalid_operation, span, "'!<' application requires form!"};
    if (expanding && !application.explicit_expansion)
        return Diag{DiagId::invalid_operation, span, "form! requires an explicit '!<' application"};
    const auto form = *target;
    auto inputs = application.arguments;
    if (application.inserted) {
        auto routed = route_argument(std::move(inputs), *application.inserted, span,
                                     form.inferred, form.external, form.defaults);
        if (!routed)
            return routed.error();
        inputs = std::move(routed).value();
    }
    auto result = apply_form_arguments(form, inputs, env, span, expansion, check_only);
    if (!result)
        return result.error();
    if (trace) {
        const bool transfers_control = expansion && expansion->transfers_control;
        trace->form_calls.push_back({span, parsent[application.callee].span,
                                    transfers_control ? std::nullopt : std::optional{*result}, expanding,
                                    expansion ? expansion->published : std::vector<std::string>{},
                                    expansion ? expansion->statements : 0, transfers_control});
    }
    // A declaration can adopt a fresh region returned by an application.
    if (created && created->contains(*result))
        *constructed_region = true;
    return result;
}

Result<CompentRef> Elaborator::apply_form_arguments(const Form& description,
    std::span<const parser::ParsentRef> inputs, const semantic::LexicalScope& env, Span span,
    FormExpansion* expansion, bool check_only) {
    const auto form = description;
    if (!form.inferred.empty() || std::ranges::any_of(form.defaults, [](auto value) { return value.has_value(); }))
        return apply_inferred_form(form, inputs, env, span, expansion, nullptr, check_only);
    std::vector<std::variant<parser::ParsentRef, EntRef>> flattened;
    std::size_t cursor = 0;
    auto fill = [&](bool reserve_suffix = false) -> Status {
        while (!inputs.empty() && (reserve_suffix || cursor == flattened.size())) {
            const auto argument = inputs.front();
            inputs = inputs.subspan(1);
            if (const auto* spread = std::get_if<parser::Solve>(&parsent[argument].as)) {
                auto operand = elaborate_compent(spread->operand, env, Access::raw);
                if (!operand)
                    return operand.error();
                if (const auto* pack = std::get_if<Pack>(&ctx[*operand])) {
                    record_list_expansion(argument, pack->parts.size(), pack->members);
                    for (auto part : pack->parts)
                        flattened.emplace_back(EntRef{part, parsent[argument].span});
                    continue;
                }
            }
            flattened.emplace_back(argument);
        }
        return std::monostate{};
    };
    const auto wrong_count = [&] {
        return Diag{DiagId::invalid_operation, span, "wrong form argument count"};
    };
    std::vector<EntRef> arguments;
    ConceptMembers evidence;
    for (std::size_t i = 0; i < form.parameters.size(); ++i) {
        auto expected = form.parameters[i];
        if (const auto* reference = std::get_if<ParameterReference>(&ctx[expected]))
            expected = arguments[reference->index].id;
        const auto* pattern = std::get_if<Patt>(&ctx[expected]);
        const auto matcher = pattern ? pattern->lexical : nullptr;
        const bool repeats = form.repeated == i;
        std::optional<std::size_t> remaining = 1;
        if (repeats) {
            const auto suffix = form.parameters.size() - i - 1;
            remaining.reset();
            if (suffix) {
                if (auto status = fill(true); !status)
                    return status.error();
                if (flattened.size() - cursor < suffix)
                    return wrong_count();
                remaining = flattened.size() - cursor - suffix;
            }
        }
        Pack repeated;
        while (!remaining || *remaining) {
            if (auto status = fill(); !status)
                return status.error();
            if (cursor == flattened.size()) {
                if (remaining)
                    return wrong_count();
                break;
            }
            if (remaining)
                --*remaining;
            const auto item = flattened[cursor++];
            auto argument = [&]() -> Result<EntRef> {
                if (const auto* value = std::get_if<EntRef>(&item))
                    return *value;
                const auto ref = std::get<parser::ParsentRef>(item);
                const auto& operand = parsent[ref];
                if (matcher || constraint_kind(expected, ctx) != Kind::name)
                    return resolve_compent(ref, env);
                auto name = elaborate_compent(ref, env, Access::direct);
                if (!name)
                    return name.error();
                return EntRef{*name, operand.span};
            }();
            if (!argument)
                return argument.error();
            if (matcher) {
                auto matched = apply_lexical(*matcher, *argument, env);
                if (!matched)
                    return matched.error();
                argument = EntRef{*matched, argument->span};
            } else {
                auto matched = matches_constraint(*argument, expected, &evidence);
                if (!matched)
                    return matched.error();
                if (!*matched) {
                    if (auto kind = constraint_kind(expected, ctx))
                        return Diag{DiagId::invalid_operation, argument->span,
                            "form argument must be of kind '" + std::string(kind_spelling(*kind)) + "'"};
                    return Diag{DiagId::invalid_operation, argument->span, "form argument does not fit its type"};
                }
            }
            if (repeats)
                repeated.parts.push_back(argument->id);
            else
                arguments.push_back(*argument);
        }
        if (repeats)
            arguments.push_back({ctx.intern_pack(std::move(repeated)), span});
    }
    for (;;) {
        if (auto status = fill(); !status)
            return status.error();
        if (cursor == flattened.size())
            break;
        if (form.tail != parser::ParameterTail::rest)
            return wrong_count();
        if (auto ref = std::get_if<parser::ParsentRef>(&flattened[cursor++]))
            if (auto value = resolve_compent(*ref, env); !value)
                return value.error();
    }
    return check_only ? Result<CompentRef>{Compctx::unit}
                      : invoke_form(form, arguments, span, &evidence, &env, expansion);
}

Result<CompentRef> Elaborator::apply_inferred_form(const Form& form,
    std::span<const parser::ParsentRef> inputs, const semantic::LexicalScope& env, Span span,
    FormExpansion* expansion, const parser::Call* call, bool check_only,
    std::span<const CompentRef> operator_parameters) {
    const auto& body = std::get<FormBody>(form.body);
    const auto& definition = std::get<parser::Form>((*body.source)[body.definition].as);
    const auto count = form.parameters.size();
    if (form.tail != parser::ParameterTail::none || inputs.size() > count)
        return Diag{DiagId::invalid_operation, span,
                    "inference and defaults currently require a fixed form parameter list"};
    std::vector<std::optional<EntRef>> slots(count);
    const auto inferred = [&](std::size_t i) { return std::ranges::binary_search(form.inferred, i); };
    const auto parameter = [&](std::string_view name) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < count; ++i)
            if (name != "_" && definition.parameters[i].name.text == name)
                return i;
        return {};
    };
    const auto omitted = [&](parser::ParsentRef ref) {
        const auto* name = std::get_if<parser::Name>(&parsent[ref].as);
        return name && !name->builtin && name->text == "_";
    };
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto ref = inputs[i];
        if (omitted(ref))
            continue;
        if (constraint_kind(form.parameters[i], ctx) == Kind::name) {
            auto name = elaborate_compent(ref, env, Access::direct);
            if (!name)
                return name.error();
            slots[i] = EntRef{*name, parsent[ref].span};
        } else {
            auto value = resolve_compent(ref, env);
            if (!value)
                return value.error();
            slots[i] = *value;
        }
    }
    std::vector<bool> holes(count);
    for (std::size_t i = 0; i < count; ++i)
        holes[i] = inferred(i) && !slots[i];
    const auto unify = [&](std::size_t i, EntRef evidence) -> Status {
        if (!holes[i])
            return std::monostate{};
        if (slots[i] && slots[i]->id != evidence.id)
            return Diag{DiagId::invalid_operation, evidence.span,
                        "conflicting deductions for '" + definition.parameters[i].name.text + "'"};
        slots[i] = evidence;
        return std::monostate{};
    };
    const auto depend = [&](std::size_t i) -> Status {
        if (!slots[i])
            return std::monostate{};
        if (const auto* ref = std::get_if<ParameterReference>(&ctx[form.parameters[i]]))
            if (auto type = ctx.type_of_value(slots[i]->id))
                return unify(ref->index, {*type, slots[i]->span});
        return std::monostate{};
    };
    for (std::size_t i = 0; i < count; ++i)
        if (auto status = depend(i); !status)
            return status.error();

    if (call && std::ranges::any_of(holes, [](bool missing) { return missing; })) {
        auto result = std::get_if<parser::ParsentRef>(&definition.body)
            ? std::optional{std::get<parser::ParsentRef>(definition.body)} : std::nullopt;
        if (const auto* scope = std::get_if<parser::Scope>(&definition.body)) {
            result = scope->tail;
            if (!result && scope->statements.size() == 1) {
                if (const auto* statement = std::get_if<parser::DoStmt>(&scope->statements.front())) {
                    if (const auto* exit = std::get_if<parser::Exit>(&(*body.source)[statement->value].as);
                        exit && exit->kind == ExitKind::done && !exit->label)
                        result = exit->value;
                }
            }
        }
        while (result) {
            const auto* group = std::get_if<parser::Group>(&(*body.source)[*result].as);
            if (!group)
                break;
            result = group->inner;
        }
        const auto* fn = result ? std::get_if<parser::Fn>(&(*body.source)[*result].as) : nullptr;
        if (fn) {
            const auto deduce = [&](auto&& self, parser::ParsentRef ref, EntRef type) -> Status {
                const auto& syntax = (*body.source)[ref].as;
                if (const auto* name = std::get_if<parser::Name>(&syntax); name && !name->builtin) {
                    if (const auto i = parameter(name->text))
                        return unify(*i, type);
                } else if (const auto* group = std::get_if<parser::Group>(&syntax); group && group->inner) {
                    return self(self, *group->inner, type);
                } else if (const auto* pointer = std::get_if<parser::Pointer>(&syntax)) {
                    if (const auto* actual = type_if<Pointer>(&ctx[type.id]); actual && actual->writable == pointer->writable)
                        return self(self, pointer->operand, {actual->target, type.span});
                } else if (const auto* slice = std::get_if<parser::Slice>(&syntax); slice && !slice->range) {
                    if (const auto* actual = type_if<Slice>(&ctx[type.id]))
                        return self(self, slice->base, {actual->element, type.span});
                } else if (const auto* array = std::get_if<parser::Subscript>(&syntax)) {
                    if (const auto* actual = type_if<Array>(&ctx[type.id])) {
                        const auto element = actual->element;
                        const auto extent = actual->extent;
                        const auto index_enum = actual->index_enum;
                        if (auto status = self(self, array->base, {element, type.span}); !status)
                            return status;
                        auto index_type = index_enum.value_or(ctx.intern_literal(Number{ValueType::usize,
                            static_cast<std::uint64_t>(extent)}));
                        return self(self, array->index, {index_type, type.span});
                    }
                }
                return std::monostate{};
            };
            const auto contains_hole = [&](auto&& self, parser::ParsentRef ref) -> bool {
                const auto& syntax = (*body.source)[ref].as;
                if (const auto* name = std::get_if<parser::Name>(&syntax); name && !name->builtin) {
                    if (const auto i = parameter(name->text))
                        return holes[*i];
                } else if (const auto* group = std::get_if<parser::Group>(&syntax); group && group->inner) {
                    return self(self, *group->inner);
                } else if (const auto* pointer = std::get_if<parser::Pointer>(&syntax)) {
                    return self(self, pointer->operand);
                } else if (const auto* slice = std::get_if<parser::Slice>(&syntax); slice && !slice->range) {
                    return self(self, slice->base);
                } else if (const auto* array = std::get_if<parser::Subscript>(&syntax)) {
                    return self(self, array->base) || self(self, array->index);
                }
                return false;
            };
            for (std::size_t i = 0; i < operator_parameters.size() && i < fn->parameters.size(); ++i)
                if (auto status = deduce(deduce, fn->parameters[i].type, {operator_parameters[i], span}); !status)
                    return status.error();
            for (std::size_t i = 0; operator_parameters.empty() &&
                    i < call->arguments.size() && i < fn->parameters.size(); ++i) {
                const auto ref = call->arguments[i];
                if (omitted(ref) || !contains_hole(contains_hole, fn->parameters[i].type))
                    continue;
                auto value = runtime_value(ref, env);
                if (!value)
                    return value.error();
                if (auto type = ctx.type_of_value(value->id))
                    if (auto status = deduce(deduce, fn->parameters[i].type, {*type, value->span}); !status)
                        return status.error();
            }
        }
    }
    // Fill ordinary defaults first: their types can be evidence for an inferred slot.
    for (std::size_t i = 0; i < count; ++i) {
        if (!inferred(i) && !slots[i] && i < form.defaults.size() && form.defaults[i])
            slots[i] = EntRef{*form.defaults[i], span};
        if (!inferred(i))
            if (auto status = depend(i); !status)
                return status.error();
    }
    // Inferred defaults are fallbacks, not competing evidence from the caller.
    for (std::size_t i = 0; i < count; ++i) {
        if (inferred(i) && !slots[i] && i < form.defaults.size() && form.defaults[i])
            slots[i] = EntRef{*form.defaults[i], span};
    }
    std::vector<EntRef> arguments;
    ConceptMembers evidence;
    for (std::size_t i = 0; i < count; ++i) {
        if (!slots[i])
            return Diag{DiagId::invalid_operation, span,
                        std::string(inferred(i) ? "cannot infer '" : "missing argument for '") +
                        definition.parameters[i].name.text + "'"};
        auto expected = form.parameters[i];
        if (const auto* ref = std::get_if<ParameterReference>(&ctx[expected])) {
            if (!slots[ref->index])
                return Diag{DiagId::invalid_operation, span, "unresolved form parameter dependency"};
            expected = slots[ref->index]->id;
        }
        const auto* pattern = std::get_if<Patt>(&ctx[expected]);
        const auto matcher = pattern ? pattern->lexical : nullptr;
        if (matcher) {
            auto matched = apply_lexical(*matcher, *slots[i], env);
            if (!matched)
                return matched.error();
            arguments.push_back({*matched, slots[i]->span});
        } else {
            auto matched = matches_constraint(*slots[i], expected, &evidence);
            if (!matched)
                return matched.error();
            if (!*matched)
                return Diag{DiagId::invalid_operation, slots[i]->span, "form argument does not fit its constraint"};
            arguments.push_back(*slots[i]);
        }
    }
    return check_only ? Result<CompentRef>{Compctx::unit}
                      : invoke_form(form, arguments, span, &evidence, &env, expansion);
}

Result<CompentRef> Elaborator::invoke_form(const Form& form, const std::vector<EntRef>& arguments,
                                           Span span, const ConceptMembers* evidence,
                                           const semantic::LexicalScope* caller, FormExpansion* expansion) {
    constexpr std::size_t max_form_depth = 64;
    if (form_depth >= max_form_depth)
        return Diag{DiagId::invalid_operation, span, "form application depth limit exceeded"};
    ++form_depth;
    auto result = std::visit(
        [&](const auto& body) -> Result<CompentRef> {
            using Body = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<Body, BuiltinForm>)
                return comptime_assert(arguments.front(), span, ctx,
                                           trace ? &trace->evaluations : nullptr);
            else
                return run_form(body, arguments, span, evidence, caller, expansion);
        },
        form.body);
    auto checked = [&]() -> Result<CompentRef> {
        if (!result || !form.result || (expansion && !expansion->falls_through))
            return result;
        auto constraint = *form.result;
        if (const auto* reference = std::get_if<ParameterReference>(&ctx[constraint]))
            constraint = arguments[reference->index].id;
        auto matched = matches_constraint({*result, span}, constraint);
        if (!matched)
            return matched.error();
        if (*matched)
            return result;
        if (auto kind = constraint_kind(constraint, ctx))
            return Diag{DiagId::invalid_operation, span,
                        "form result must be of kind '" + std::string(kind_spelling(*kind)) + "'"};
        return Diag{DiagId::invalid_operation, span, "form result does not fit its type"};
    }();
    --form_depth;
    return checked;
}
} // namespace islang
