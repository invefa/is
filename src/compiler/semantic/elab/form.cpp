#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <array>

namespace islang {
namespace {
Result<CompentRef> comptime_assert(EntRef condition, Span call, Compctx& ctx,
                                        Evaluations* trace) {
    if (ctx.value_type(condition.id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, condition.span, "assert_const requires bool"};
    auto result = evaluate(condition, ctx, trace);
    if (!result)
        return result.error();
    if (*result == Compctx::boolean(false))
        return Diag{DiagId::invalid_operation, call, "assertion failed"};
    return Compctx::unit;
}
} // namespace

Result<CompentRef> Elaborator::elaborate_constraint(parser::ParsentRef ref, const semantic::Scope& env) {
    const auto& syntax = parsent[ref];
    if (syntax.span.begin == syntax.span.end)
        if (auto kind = kind_reference(parsent, ref))
            return builtin_kind(ctx, builtins, *kind);
    auto compent = use(ref, env);
    if (!compent)
        return compent.error();
    const auto& value = ctx[compent->id];
    if (auto prototype = std::get_if<FnProto>(&value))
        return prototype->signature;
    if (std::holds_alternative<Pattern>(value) ||
        ctx.is_type(compent->id))
        return compent->id;
    if (auto form = std::get_if<Form>(&value); form && form->parameters.size() == 1)
        return compent->id;
    return Diag{DiagId::invalid_operation, syntax.span,
                "constraint requires a type, pattern or single-parameter form"};
}

Result<bool> Elaborator::matches_constraint(EntRef target, CompentRef constraint,
                                            ConceptMembers* evidence) {
    if (std::holds_alternative<Pattern>(ctx[constraint])) {
        auto result = match_pattern(constraint, target);
        if (!result)
            return result.error();
        return result->possible;
    }
    if (std::holds_alternative<Form>(ctx[constraint]))
        return test_concept_form(constraint, target, evidence);
    return ctx.type_of_value(target.id) == constraint;
}

std::optional<CompentRef> Elaborator::infer_form_result(const parser::Form& syntax, const Form& form,
                                                      parser::ParsentRef result) const {
    const auto& node = parsent[result].as;
    if (std::holds_alternative<parser::PatternExpression>(node))
        return builtin_kind(ctx, builtins, Kind::pattern);
    if (std::holds_alternative<parser::Concept>(node))
        return builtin_kind(ctx, builtins, Kind::concept_);
    if (auto group = std::get_if<parser::Group>(&node))
        return group->inner ? infer_form_result(syntax, form, *group->inner) : builtin_kind(ctx, builtins, Kind::literal);
    if (auto name = std::get_if<parser::Name>(&node)) {
        for (std::size_t i = 0; i < syntax.parameters.size(); ++i) {
            if (syntax.parameters[i].name.text != name->text || name->text == "_")
                continue;
            auto declared = form.parameters[i];
            auto kind = constraint_kind(declared, ctx);
            if (kind && (*kind == Kind::name || *kind == Kind::constscope))
                return {};
            return declared;
        }
    }
    if (std::holds_alternative<parser::Literal>(node) ||
        std::holds_alternative<parser::StringLiteral>(node))
        return builtin_kind(ctx, builtins, Kind::literal);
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
                                            const semantic::Scope& env) {
    const auto& definition = std::get<parser::Form>(parsent[ref].as);
    Form form{{}, {}, FormBody{source, ref, env.capture()}};
    if (definition.result) {
        auto kind = elaborate_constraint(*definition.result, env);
        if (!kind)
            return kind.error();
        form.result = *kind;
    }
    std::set<std::string_view> names;
    for (const auto& parameter : definition.parameters) {
        if (parameter.name.text != "_" && !names.insert(parameter.name.text).second)
            return Diag{DiagId::duplicate_binding, parameter.name.span, "duplicate form parameter"};
        auto kind = elaborate_constraint(parameter.constraint, env);
        if (!kind)
            return kind.error();
        form.parameters.push_back(*kind);
    }
    if (!form.result)
        if (auto result = std::get_if<parser::ParsentRef>(&definition.body))
            form.result = infer_form_result(definition, form, *result);
    return ctx.add(std::move(form));
}

Result<CompentRef> Elaborator::run_form(const FormBody& body,
                                       const std::vector<EntRef>& arguments, Span span) {
    const auto& definition = std::get<parser::Form>((*body.source)[body.definition].as);
    if (trace)
        form_definitions.push_back((*body.source)[body.definition].span);
    semantic::Scope captured{nullptr, body.captures};
    semantic::Scope local{&captured};
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto& parameter = definition.parameters[i].name;
        if (parameter.text != "_") {
            local.bindings.emplace_back(parameter.text, arguments[i].id, parameter.span);
            record(parameter.span, arguments[i].id, OccurrenceRole::parameter);
        }
    }

    auto result = [&]() -> Result<CompentRef> {
        if (auto expr = std::get_if<parser::ParsentRef>(&definition.body))
            return elaborate_compent(*expr, local);
        auto constructed = construct(std::get<parser::Scope>(definition.body), local, span,
                                     Construction::form);
        if (!constructed)
            return constructed.error();
        return constructed->compent;
    }();
    if (trace)
        form_definitions.pop_back();
    return result;
}

Result<CompentRef> Elaborator::apply_form(const parser::FormApplication& application,
                                         const semantic::Scope& env, Span span,
                                         bool* constructed_region) {
    auto first_new = ctx.next_ref();
    auto callee    = use(application.callee, env);
    if (!callee)
        return callee.error();
    auto target = std::get_if<Form>(&ctx[callee->id]);
    if (!target)
        return Diag{DiagId::invalid_operation, span, "form application requires a form"};

    // Elaboration of an argument or the body can grow the compent table.
    const auto form = *target;
    if (application.arguments.size() != form.parameters.size())
        return Diag{DiagId::invalid_operation, span, "wrong form argument count"};

    std::vector<EntRef> arguments;
    ConceptMembers evidence;
    for (auto argument : application.arguments) {
        auto expected = form.parameters[arguments.size()];
        auto compent = [&]() -> Result<EntRef> {
            if (constraint_kind(expected, ctx) == Kind::name) {
                auto name = elaborate_compent(argument, env, Access::direct);
                if (!name)
                    return name.error();
                return EntRef{*name, parsent[argument].span};
            }
            return use(argument, env);
        }();
        if (!compent)
            return compent.error();
        auto matched = matches_constraint(*compent, expected, &evidence);
        if (!matched)
            return matched.error();
        if (!*matched) {
            if (auto kind = constraint_kind(expected, ctx))
                return Diag{DiagId::invalid_operation, compent->span,
                            "form argument must be of kind '" + std::string(kind_spelling(*kind)) + "'"};
            return Diag{DiagId::invalid_operation, compent->span, "form argument does not fit its type"};
        }
        arguments.push_back(*compent);
    }

    auto result = invoke_form(form, arguments, span, &evidence);
    if (!result)
        return result.error();
    // A declaration can adopt a fresh region returned by an application.
    if (constructed_region && *result >= first_new && std::holds_alternative<Region>(ctx[*result]))
        *constructed_region = true;
    return result;
}

Result<CompentRef> Elaborator::invoke_form(const Form& form, const std::vector<EntRef>& arguments,
                                           Span span, const ConceptMembers* evidence) {
    constexpr std::size_t max_form_depth = 64;
    if (form_depth >= max_form_depth)
        return Diag{DiagId::invalid_operation, span, "form application depth limit exceeded"};
    ++form_depth;
    const auto* previous = confirmed_members;
    if (evidence && !evidence->empty())
        confirmed_members = evidence;
    auto result = std::visit(
        [&](const auto& body) -> Result<CompentRef> {
            using Body = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<Body, BuiltinForm>)
                return comptime_assert(arguments.front(), span, ctx,
                                           trace ? &trace->evaluations : nullptr);
            else
                return run_form(body, arguments, span);
        },
        form.body);
    auto checked = [&]() -> Result<CompentRef> {
        if (!result || !form.result)
            return result;
        auto matched = matches_constraint({*result, span}, *form.result);
        if (!matched)
            return matched.error();
        if (*matched)
            return result;
        if (auto kind = constraint_kind(*form.result, ctx))
            return Diag{DiagId::invalid_operation, span,
                        "form result must be of kind '" + std::string(kind_spelling(*kind)) + "'"};
        return Diag{DiagId::invalid_operation, span, "form result does not fit its type"};
    }();
    confirmed_members = previous;
    --form_depth;
    return checked;
}

Result<bool> Elaborator::test_concept_form(CompentRef id, EntRef argument, ConceptMembers* evidence) {
    const auto form = std::get<Form>(ctx[id]);
    auto accept = matches_constraint(argument, form.parameters.front());
    if (!accept || !*accept)
        return accept;
    auto result = invoke_form(form, {argument}, argument.span);
    if (!result)
        return result.error();
    if (std::holds_alternative<Concept>(ctx[*result])) {
        auto checked = evaluate_concept(*result, argument.span, evidence);
        if (!checked)
            return checked.error();
        return *checked == Compctx::boolean(true);
    }
    if (ctx.type_of_value(*result) != Compctx::bool_type)
        return Diag{DiagId::invalid_operation, argument.span, "constraint form must return a concept or comptime bool"};
    auto folded = eval_constant(as_value({*result, argument.span}));
    if (!folded)
        return folded.error();
    return *folded == Compctx::boolean(true);
}
} // namespace islang
