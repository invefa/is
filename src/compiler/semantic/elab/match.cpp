#include "elaborator.hpp"

namespace islang {
EntRef Elaborator::stage_pattern_subject(EntRef value, CompentRef type, SemTree& program) {
    if (type == Compctx::unit)
        return stage_value(value, program);

    // Check exhaustiveness against the whole type, even for a literal subject.
    auto temporary = ctx.add(Region{type, RegionAccess::immutable, value});
    adopt_region(temporary);
    program.statements.emplace_back(Declare{{temporary, value.span}, value});
    return read_value({temporary, value.span});
}

Result<CompentRef> Elaborator::elaborate_match(const parser::Match& syntax, const semantic::LexicalScope& env,
                                                Span span, std::optional<CompentRef> expected) {
    auto value = runtime_value(syntax.subject, env);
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
    for (const auto& arm : syntax.arms) {
        const auto arm_span = parsent[arm.pattern].span;
        if (uncovered.empty())
            return Diag{DiagId::invalid_operation, arm_span, "unreachable match arm"};
        auto pattern = elaborate_patt(arm.pattern, env, enumeration ? std::optional{type} :
                                        std::nullopt);
        if (!pattern)
            return pattern.error();
        if (auto status = validate_patt(*pattern, arm_span); !status)
            return status.error();
        auto checked = match_patt(*pattern, subject, true);
        if (!checked)
            return checked.error();
        if (!checked->possible)
            return Diag{DiagId::invalid_operation, arm_span, "match pattern cannot match the subject type"};

        bool reachable = false;
        std::vector<std::optional<CompentRef>> remaining;
        for (auto candidate : uncovered) {
            auto test_subject = candidate && type == Compctx::bool_type
                ? EntRef{*candidate, subject.span} : subject;
            auto test = match_patt(*pattern, test_subject, true, tagged ? candidate :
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

        semantic::LexicalScope local{&env};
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
