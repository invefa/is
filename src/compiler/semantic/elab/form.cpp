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
            for (std::size_t i = 0; i < form.parameters.size(); ++i)
                if (definition.parameters[i].name.text == identifier->text) {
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
        if (parameter.name.text != "_" && !names.insert(parameter.name.text).second)
            return Diag{DiagId::duplicate_binding, parameter.name.span, "duplicate form parameter"};
        auto kind = designation(parameter.constraint);
        if (!kind)
            return kind.error();
        form.parameters.push_back(*kind);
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
                                         FormExpansion* expansion) {
    std::optional<Compctx::RegionCreations> created;
    if (constructed_region)
        created.emplace(ctx);
    auto callee = known_callee ? Result<EntRef>{EntRef{*known_callee, parsent[application.callee].span}}
                              : resolve_compent(application.callee, env);
    if (!callee)
        return callee.error();
    auto target = std::get_if<Form>(&ctx[callee->id]);
    if (!target)
        return Diag{DiagId::invalid_operation, span, "form application requires a form"};
    const auto* defined = std::get_if<FormBody>(&target->body);
    const bool expanding = defined && std::get<parser::Form>((*defined->source)[defined->definition].as).expanding;
    if (application.explicit_expansion && !expanding)
        return Diag{DiagId::invalid_operation, span, "'!<' application requires form!"};
    if (expanding && !application.explicit_expansion && !known_callee)
        return Diag{DiagId::invalid_operation, span, "form! requires an explicit '!<' application"};
    auto result = apply_form_arguments(*target, application.arguments, env, span, expansion);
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
    FormExpansion* expansion) {
    const auto form = description;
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
    return invoke_form(form, arguments, span, &evidence, &env, expansion);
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
