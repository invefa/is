#include "elaborator.hpp"
#include <set>

namespace islang {
Result<CompentRef> Elaborator::elaborate_enum_init(const parser::StructInit& syntax,
                                                   const semantic::Scope& env, CompentRef type) {
    const auto span = parsent[syntax.type].span;
    if (!syntax.arguments.empty() || !syntax.body || syntax.body->statements.size() != 1)
        return Diag{DiagId::invalid_initializer, span, "enum constructor requires exactly one variant assignment"};
    const auto* assignment = std::get_if<parser::Assignment>(&syntax.body->statements.front());
    if (!assignment || !assignment->compound.empty())
        return Diag{DiagId::invalid_initializer, span, "enum constructor requires exactly one variant assignment"};

    const auto& lhs = parsent[assignment->lhs];
    const auto* selection = std::get_if<parser::Dot>(&lhs.as);
    const auto* subject = selection ? std::get_if<parser::Name>(&parsent[selection->lhs].as) : nullptr;
    const auto* member = selection ? std::get_if<parser::Name>(&parsent[selection->rhs].as) : nullptr;
    if (!subject || subject->text != "_" || !member)
        return Diag{DiagId::invalid_initializer, lhs.span, "expected an enum variant selector '_.name'"};

    const auto* binding = lookup_member(type, member->text);
    if (!binding)
        return Diag{DiagId::unknown_member, member->span, "unknown enum variant '" + member->text + "'"};
    const auto variant = binding->target;
    record(member->span, variant, OccurrenceRole::reference, binding->declaration);
    return initialize_variant(variant, assignment->rhs, env);
}

Result<CompentRef> Elaborator::initialize_variant(CompentRef id, parser::ParsentRef payload,
                                                   const semantic::Scope& env) {
    const auto type = std::get<EnumVariant>(ctx[id]).payload;
    const auto span = parsent[payload].span;
    if (type != Compctx::unit && !is_stored_value(ctx.value_type_of(type)))
        return Diag{DiagId::invalid_initializer, span, "enum payload has no runtime storage"};
    auto value = runtime_value(payload, env, type);
    if (!value)
        return value.error();
    if (ctx.type_of_value(value->id) != type)
        return Diag{DiagId::invalid_initializer, span, "enum payload type mismatch"};
    return ctx.add(EnumInit{id, value->id == Compctx::unit ? std::nullopt : std::optional{*value}});
}

Result<CompentRef> Elaborator::construct_variant(CompentRef id, const parser::Call& call,
                                                  const semantic::Scope& env, Span span) {
    const auto variant = std::get<EnumVariant>(ctx[id]);
    const auto lower = [&](EnumPayload payload, std::optional<EntRef> value) {
        if (trace) {
            auto& site = trace->enum_calls[{span.begin, span.end}];
            if (!site.saw_variant && !site.saw_function)
                site.selection = EnumCall{id, payload};
            else if (site.selection &&
                     (site.selection->variant != id || site.selection->payload != payload))
                site.selection.reset();
            site.saw_variant = true;
            record_type_path(parsent[call.callee].span, variant.owner, env);
            if (payload == EnumPayload::structure)
                record_type_path(span, variant.payload, env);
        }
        return ctx.add(EnumInit{id, value});
    };
    if (variant.payload == Compctx::unit) {
        if (!call.arguments.empty())
            return Diag{DiagId::invalid_initializer, span, "enum variant has no payload"};
        return lower(EnumPayload::unit, {});
    }
    if (!is_stored_value(ctx.value_type_of(variant.payload)))
        return Diag{DiagId::invalid_initializer, span, "enum payload has no runtime storage"};

    if (call.arguments.size() == 1) {
        auto value = runtime_value(call.arguments.front(), env, variant.payload);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) == variant.payload)
            return lower(EnumPayload::single, *value);
    }

    // A positional constructor can supply the fields of a compound payload directly.
    std::vector<CompentRef> parts;
    const auto& payload = ctx[variant.payload];
    const auto* tuple = std::get_if<Tuple>(&payload);
    const auto* structure = std::get_if<Struct>(&payload);
    if (tuple) {
        parts = tuple->parts;
    } else if (structure) {
        for (auto field : structure->fields)
            parts.push_back(ctx.region_of(field)->type);
    } else {
        return Diag{DiagId::invalid_initializer, span, "enum payload type mismatch"};
    }
    if (call.arguments.size() > parts.size() || (tuple && parts.size() != call.arguments.size()))
        return Diag{DiagId::invalid_initializer, span, "wrong enum payload argument count"};
    if (structure)
        for (auto i = call.arguments.size(); i < parts.size(); ++i)
            if (!ctx.field_initializer(structure->fields[i], {}, i, span))
                return Diag{DiagId::invalid_initializer, span, "enum struct payload is missing a required field"};

    bool tuple_payload = tuple != nullptr;
    std::vector<EntRef> arguments;
    for (std::size_t i = 0; i < call.arguments.size(); ++i) {
        auto value = runtime_value(call.arguments[i], env, parts[i]);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) != parts[i])
            return Diag{DiagId::invalid_initializer, value->span, "enum payload component type mismatch"};
        arguments.push_back(*value);
    }
    auto packed = tuple_payload ? ctx.add(TupleInit{variant.payload, std::move(arguments)})
                                : ctx.add(StructInit{variant.payload, std::move(arguments)});
    return lower(tuple_payload ? EnumPayload::tuple : EnumPayload::structure, EntRef{packed, span});
}

Result<CompentRef> Elaborator::elaborate_match(const parser::Match& form, const semantic::Scope& env,
                                                Span span, std::optional<CompentRef> expected) {
    auto value = runtime_value(form.subject, env);
    if (!value)
        return value.error();
    const auto type = *ctx.type_of_value(value->id);
    const bool enumeration = std::holds_alternative<Enum>(ctx[type]);
    const bool tagged = enumeration || std::holds_alternative<Sum>(ctx[type]);
    if (enumeration && std::get<Enum>(ctx[type]).variants.empty())
        return Diag{DiagId::invalid_operation, value->span, "match requires a nonempty enum type"};

    SemTree program{};
    auto subject = stage_pattern_subject(*value, type, program);

    struct Arm {
        std::optional<EntRef> condition;
        EntRef value;
    };
    std::vector<Arm> arms;
    std::vector<std::optional<CompentRef>> uncovered;
    if (const auto* enumeration = std::get_if<Enum>(&ctx[type])) {
        for (const auto& variant : enumeration->variants)
            uncovered.push_back(variant.target);
    } else if (const auto* sum = std::get_if<Sum>(&ctx[type])) {
        uncovered.assign(sum->variants.begin(), sum->variants.end());
    } else if (type == Compctx::bool_type) {
        uncovered = {Compctx::boolean(false), Compctx::boolean(true)};
    } else {
        uncovered.push_back(std::nullopt);
    }

    std::optional<CompentRef> result;
    for (const auto& arm : form.arms) {
        const auto arm_span = parsent[arm.pattern].span;
        if (uncovered.empty())
            return Diag{DiagId::invalid_operation, arm_span, "unreachable match arm"};
        auto pattern = elaborate_pattern(arm.pattern, env, enumeration ? std::optional{type} :
                                        std::nullopt);
        if (!pattern)
            return pattern.error();
        if (auto status = validate_pattern(*pattern, arm_span); !status)
            return status.error();
        auto checked = match_pattern(*pattern, subject, true);
        if (!checked)
            return checked.error();
        if (!checked->possible)
            return Diag{DiagId::invalid_operation, arm_span, "match pattern cannot match the subject type"};

        bool reachable = false;
        std::vector<std::optional<CompentRef>> remaining;
        for (auto candidate : uncovered) {
            auto test_subject = candidate && type == Compctx::bool_type
                ? EntRef{*candidate, subject.span} : subject;
            auto test = match_pattern(*pattern, test_subject, true, tagged ? candidate :
                                      std::nullopt);
            if (!test)
                return test.error();
            reachable |= test->possible;
            if (!test->possible || test->condition)
                remaining.push_back(candidate);
        }
        if (!reachable)
            return Diag{DiagId::invalid_operation, arm_span,
                        tagged ? "duplicate match variant" : "unreachable match arm"};
        uncovered = std::move(remaining);

        semantic::Scope local{&env};
        SemTree branch{};
        if (auto status = bind_captures(checked->captures, local, &branch); !status)
            return status.error();
        auto body = runtime_value(arm.value, local, expected ? expected : result);
        if (!body)
            return body.error();
        auto arm_type = *ctx.type_of_value(body->id);
        if (arm_type != Compctx::never_type) {
            if ((result && result != arm_type) || (expected && expected != arm_type))
                return Diag{DiagId::invalid_operation, body->span, "match arm result type mismatch"};
            result = arm_type;
        }
        auto branch_value = *body;
        if (!branch.statements.empty()) {
            branch.tail = *body;
            branch.result = arm_type;
            branch_value = {ctx.add(Scope{std::move(branch)}), body->span};
        }
        arms.push_back({checked->condition, branch_value});
    }
    if (!uncovered.empty())
        return Diag{DiagId::invalid_operation, span, "non-exhaustive match"};
    auto result_type = result.value_or(Compctx::never_type);
    auto body = arms.back().value;
    for (auto it = std::next(arms.rbegin()); it != arms.rend(); ++it)
        body = {ctx.add(Expr{result_type, Conditional{*it->condition, it->value, body}}), span};
    program.tail = body;
    program.result = result_type;
    return ctx.add(Expr{result_type, Match{std::move(program)}});
}
} // namespace islang
