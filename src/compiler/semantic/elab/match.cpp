#include "elaborator.hpp"
#include <algorithm>
#include <limits>

namespace islang {
namespace {
struct Interval {
    std::uint64_t first, last;
};
using Intervals = std::vector<Interval>;

void subtract(Intervals& remaining, Interval covered) {
    Intervals next;
    for (auto part : remaining) {
        if (covered.last < part.first || part.last < covered.first) {
            next.push_back(part);
            continue;
        }
        if (part.first < covered.first)
            next.push_back({part.first, covered.first - 1});
        if (covered.last < part.last)
            next.push_back({covered.last + 1, part.last});
    }
    remaining = std::move(next);
}

struct MatchCoverage {
    const Compctx& ctx;
    EntRef subject;
    ValueType scalar;
    bool slice;
    std::uint64_t maximum;
    Intervals remaining;

    MatchCoverage(const Compctx& context, EntRef value, CompentRef type)
        : ctx(context), subject(value), scalar(ctx.value_basetype(value.id)),
          slice(has_type<Slice>(ctx[type])), maximum(std::numeric_limits<std::uint64_t>::max()) {
        if (is_integer(scalar)) {
            const auto bits = representation_bytes(scalar) * 8;
            maximum >>= 64 - bits;
        }
        if (slice || is_integer(scalar))
            remaining.push_back({0, maximum});
    }

    // Convert signed values to their monotonically ordered unsigned representation.
    std::uint64_t position(Number number) const {
        const auto bits = number.bits & maximum;
        const bool signed_value = number_name(number.type).starts_with('i');
        return signed_value ? bits ^ ((maximum >> 1) + 1) : bits;
    }

    Intervals proven(EntRef condition) const {
        if (condition.id == Compctx::boolean(true))
            return {{0, maximum}};
        const auto* expression = std::get_if<Expr>(&ctx[condition.id]);
        if (!expression)
            return {};
        if (const auto* both = std::get_if<Conditional>(&expression->as)) {
            auto lhs = proven(both->condition);
            if (both->consequent.id == Compctx::boolean(true)) {
                auto rhs = proven(both->alternative);
                lhs.insert(lhs.end(), rhs.begin(), rhs.end());
                return lhs;
            }
            if (both->alternative.id != Compctx::boolean(false))
                return {};
            auto rhs = proven(both->consequent);
            Intervals result;
            for (auto a : lhs)
                for (auto b : rhs) {
                    Interval overlap{std::max(a.first, b.first), std::min(a.last, b.last)};
                    if (overlap.first <= overlap.last)
                        result.push_back(overlap);
                }
            return result;
        }
        const auto* comparison = std::get_if<Comparison>(&expression->as);
        if (!comparison)
            return {};
        if (slice) {
            const auto* expr = std::get_if<Expr>(&ctx[comparison->lhs.id]);
            const auto* length = expr ? std::get_if<Length>(&expr->as) : nullptr;
            if (!length || length->operand.id != subject.id)
                return {};
        } else if (comparison->lhs.id != subject.id) {
            return {};
        }
        const auto* literal = std::get_if<Literal>(&ctx[comparison->rhs.id]);
        const auto* number = literal ? std::get_if<Number>(&literal->value) : nullptr;
        if (!number || number->type != (slice ? ValueType::usize : scalar))
            return {};
        const auto bound = position(*number);
        switch (comparison->relation) {
            case Relation::equal: return {{bound, bound}};
            case Relation::unequal: return {};
            case Relation::less: return bound == 0 ? Intervals{} : Intervals{{0, bound - 1}};
            case Relation::less_equal: return {{0, bound}};
            case Relation::greater: return bound == maximum ? Intervals{} : Intervals{{bound + 1, maximum}};
            case Relation::greater_equal: return {{bound, maximum}};
        }
        return {};
    }
};
} // namespace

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
    return elaborate_value_match(syntax, *value, env, span, expected);
}

Result<Elaborator::Constructed> Elaborator::construct_match(const parser::Match& syntax,
    const semantic::LexicalScope& env, Span span, ConstructUse position, bool may_defer_value) {
    auto resolved = resolve_compent(syntax.subject, env);
    if (!resolved)
        return resolved.error();
    auto subject = *resolved;
    const bool value_subject = ctx.type_of_value(subject.id).has_value() && !ctx.is_type(subject.id);
    if (value_subject) {
        auto constant = evaluate_value(read_value(subject));
        if (constant) {
            subject.id = *constant;
        } else {
            if (!std::holds_alternative<RuntimeDependency>(constant.error()))
                return evaluation_diagnostic(constant.error());
            auto result = elaborate_value_match(syntax, read_value(subject), env, span, {});
            if (!result)
                return result.error();
            if (position == ConstructUse::binding)
                return Constructed{*result};
            return complete_construction_value({*result, span}, position, may_defer_value);
        }
    }
    const auto type = value_subject ? ctx.type_of_value(subject.id) : std::nullopt;
    const auto enumeration = type && has_type<Enum>(ctx[*type]) ? type : std::nullopt;
    semantic::ExitTarget target{ExitKind::done, ExitId{next_exit++}, {}};
    target.comptime = true;
    if (auto status = bind_exit_label(target, syntax.label, env); !status)
        return status.error();

    for (const auto& arm : syntax.arms) {
        const auto arm_span = parsent[arm.pattern].span;
        auto pattern = elaborate_patt(arm.pattern, env, enumeration,
            value_subject ? PattDomain::value : PattDomain::entity);
        if (!pattern)
            return pattern.error();
        if (auto status = validate_patt(*pattern, arm_span); !status)
            return status.error();
        auto matched = match_patt(*pattern, subject, value_subject, {}, {}, true);
        if (!matched)
            return matched.error();
        if (!matched->possible)
            continue;
        if (matched->condition) {
            auto condition = eval_constant(*matched->condition);
            if (!condition)
                return condition.error();
            if (*condition == Compctx::boolean(false))
                continue;
        }

        semantic::LexicalScope local{&env, {}, target.ignored ? nullptr : &target};
        if (auto status = bind_captures(matched->captures, local, arm_span); !status)
            return status.error();
        auto result = construct_expression(arm.value, local, Construction::constscope, position);
        if (result && result->exit && result->exit->kind == ExitKind::done &&
            (result->exit->destination == target.id || (!target.ignored && !result->exit->destination)))
            return Constructed{result->compent};
        return result;
    }
    return Diag{DiagId::invalid_operation, span, "no matching compile-time arm"};
}

Result<CompentRef> Elaborator::elaborate_value_match(const parser::Match& syntax, EntRef value,
    const semantic::LexicalScope& env, Span span, std::optional<CompentRef> expected) {
    const auto type = *ctx.type_of_value(value.id);
    const bool enumeration = has_type<Enum>(ctx[type]);
    const bool tagged = enumeration || has_type<SumType>(ctx[type]);
    if (enumeration && type_as<Enum>(ctx[type]).variants.empty())
        return Diag{DiagId::invalid_operation, value.span, "match requires a nonempty enum type"};

    SemTree program{};
    auto subject = stage_pattern_subject(value, type, program);
    semantic::ExitTarget target{ExitKind::done, ExitId{next_exit++}, {}};
    target.expected = expected;
    if (auto status = bind_exit_label(target, syntax.label, env); !status)
        return status.error();

    struct Arm {
        std::optional<EntRef> condition;
        EntRef value;
    };
    std::vector<Arm> arms;
    std::vector<std::optional<CompentRef>> uncovered;
    if (const auto* enumeration = type_if<Enum>(&ctx[type])) {
        for (const auto& variant : enumeration->variants)
            uncovered.push_back(variant.target);
    } else if (const auto* sum = type_if<SumType>(&ctx[type])) {
        uncovered.assign(sum->variants.begin(), sum->variants.end());
    } else if (type == Compctx::bool_type) {
        uncovered = {Compctx::boolean(false), Compctx::boolean(true)};
    } else {
        uncovered.push_back(std::nullopt);
    }

    MatchCoverage coverage{ctx, subject, type};
    const bool interval_coverage = !coverage.remaining.empty();
    std::optional<CompentRef> result;
    for (const auto& arm : syntax.arms) {
        const auto arm_span = parsent[arm.pattern].span;
        if (uncovered.empty())
            return Diag{DiagId::invalid_operation, arm_span, "unreachable match arm"};
        auto pattern = elaborate_patt(arm.pattern, env, enumeration ? std::optional{type} :
                                        std::nullopt, PattDomain::value);
        if (!pattern)
            return pattern.error();
        if (auto status = validate_patt(*pattern, arm_span); !status)
            return status.error();
        auto checked = match_patt(*pattern, subject, true);
        if (!checked)
            return checked.error();
        if (!checked->possible)
            return Diag{DiagId::invalid_operation, arm_span, "match pattern cannot match the subject type"};

        if (interval_coverage) {
            if (checked->condition) {
                for (auto interval : coverage.proven(*checked->condition))
                    subtract(coverage.remaining, interval);
                if (coverage.remaining.empty())
                    uncovered.clear();
            } else {
                uncovered.clear();
            }
        } else if (!tagged && type != Compctx::bool_type) {
            if (!checked->condition)
                uncovered.clear();
        } else {
            bool reachable = false;
            std::vector<std::optional<CompentRef>> remaining;
            for (auto candidate : uncovered) {
                auto test_subject = tagged ? subject : EntRef{*candidate, subject.span};
                auto test = match_patt(*pattern, test_subject, true, tagged ? candidate : std::nullopt);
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
        }

        semantic::LexicalScope local{&env, {}, target.ignored ? nullptr : &target};
        target.expected = expected ? expected : result;
        SemTree branch{};
        if (auto status = bind_captures(checked->captures, local, arm_span, &branch); !status)
            return status.error();
        auto body = runtime_value(arm.value, local, target.expected ? target.expected : target.type);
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
    if (result && target.type && result != target.type)
        return Diag{DiagId::invalid_operation, target.first_result.value_or(span),
                    "done result type differs from the match result"};
    const auto fallthrough_type = result.value_or(Compctx::never_type);
    const auto result_type = target.type.value_or(fallthrough_type);
    auto body = arms.back().value;
    for (auto it = std::next(arms.rbegin()); it != arms.rend(); ++it)
        body = {ctx.add(Expr{fallthrough_type, Conditional{*it->condition, it->value, body}}), span};
    program.tail = body;
    program.result = result_type;
    if (target.used)
        program.done_target = target.id;
    return ctx.add(Expr{result_type, Match{std::move(program)}});
}
} // namespace islang
