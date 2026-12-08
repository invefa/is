#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"

namespace islang {
Result<CompentRef> Elaborator::eval_constant(EntRef value) {
    auto result = evaluate_value(value);
    if (!result)
        return evaluation_diagnostic(result.error());
    return *result;
}

EvaluationResult<CompentRef> Elaborator::evaluate_value(EntRef value) {
    auto result = evaluate(value, ctx, trace ? &trace->evaluations : nullptr);
    if (trace && result && *result != Compctx::unit)
        trace->materialized_values.insert(*result);
    return result;
}

Result<CompentRef> Elaborator::constexpr_comparison(const parser::Binary& binary,
                                                     const semantic::LexicalScope& env) {
    auto lhs = resolve_compent(binary.lhs, env);
    if (!lhs)
        return lhs.error();
    auto rhs = resolve_compent(binary.rhs, env);
    if (!rhs)
        return rhs.error();

    bool equality = binary.op == "==";
    bool types    = ctx.is_type(lhs->id) && ctx.is_type(rhs->id);
    bool places   = ctx.region_of(lhs->id) && ctx.region_of(rhs->id);
    bool names    = std::holds_alternative<Name>(ctx[lhs->id]) &&
                    std::holds_alternative<Name>(ctx[rhs->id]);
    if (types || places || names)
        return Compctx::boolean((lhs->id == rhs->id) == equality);
    if (const auto* left = std::get_if<Patt>(&ctx[lhs->id]))
        if (const auto* right = std::get_if<Patt>(&ctx[rhs->id]))
            return Compctx::boolean((left->identity == right->identity) == equality);

    auto kind = ctx.value_basetype(lhs->id);
    if (!is_scalar(kind) || kind != ctx.value_basetype(rhs->id))
        return Diag{DiagId::invalid_operation, binary.location, "incompatible comparison operands"};
    return ctx.add(Expr{Compctx::bool_type, Comparison{equality ? Relation::equal : Relation::unequal,
                                                      read_value(*lhs), read_value(*rhs)}});
}

Result<CompentRef> Elaborator::elaborate_constexpr(parser::ParsentRef ref,
                                                   const semantic::LexicalScope& env) {
    const OperatorStage stage{constexpr_operators, true};
    const auto& node = parsent[ref];
    if (auto group = std::get_if<parser::Group>(&node.as); group && group->inner) {
        auto result = elaborate_constexpr(*group->inner, env);
        if (result)
            record(node.span, *result, OccurrenceRole::expression);
        return result;
    }
    if (const auto* loop = std::get_if<parser::While>(&node.as)) {
        auto result = construct_loop(*loop, env, node.span, ConstructUse::result);
        if (!result)
            return result.error();
        if (result->exit)
            return Diag{DiagId::invalid_operation, node.span, "compile-time loop cannot exit this expression"};
        return result->compent;
    }
    if (const auto* match = std::get_if<parser::Match>(&node.as)) {
        auto result = construct_match(*match, env, node.span, ConstructUse::result);
        if (!result)
            return result.error();
        if (result->exit)
            return Diag{DiagId::invalid_operation, node.span, "compile-time match cannot exit this expression"};
        return result->compent;
    }
    if (std::holds_alternative<parser::Conditional>(node.as)) {
        auto result = construct_expression(ref, env, Construction::constscope, ConstructUse::result);
        if (!result)
            return result.error();
        return result->compent;
    }

    if (auto binary = std::get_if<parser::Binary>(&node.as);
        binary && (binary->op == "==" || binary->op == "!="))
    {
        auto comparison = constexpr_comparison(*binary, env);
        if (!comparison)
            return comparison.error();
        record(node.span, *comparison, OccurrenceRole::expression);
        return eval_constant({*comparison, node.span});
    }

    const auto* binary = std::get_if<parser::Binary>(&node.as);
    if (binary) {
        auto result = binary_expression(*binary, env, !trace);
        if (!result || !ctx.type_of_value(*result))
            return result;
        record(node.span, *result, OccurrenceRole::expression);
        return eval_constant(read_value({*result, node.span}));
    }
    auto operand = resolve_compent(ref, env);
    if (!operand)
        return operand.error();
    if (!ctx.type_of_value(operand->id))
        return operand->id;
    return eval_constant(read_value(*operand));
}
} // namespace islang
