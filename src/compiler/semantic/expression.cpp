#include "elaborator.hpp"

namespace islang {

Result<CompentRef> Elaborator::conditional(const parser::Conditional& form,
                                           const semantic::Scope& env, Span span) {
    auto condition = runtime_value(form.condition, env);
    if (!condition)
        return condition.error();
    if (ctx.value_type(condition->id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, condition->span, "expected bool condition"};

    // Both arms must type-check, even when the condition is known at compile time.
    auto consequent = runtime_value(form.consequent, env);
    if (!consequent)
        return consequent.error();

    EntRef alternative{Compctx::unit, span};
    if (form.alternative) {
        auto value = runtime_value(*form.alternative, env);
        if (!value)
            return value.error();
        alternative = *value;
    }

    if (ctx.value_type(consequent->id) != ctx.value_type(alternative.id))
        return Diag{DiagId::invalid_operation, span, "conditional branch type mismatch"};
    return ctx.add(Expr{*ctx.type_of_value(consequent->id),
                        Conditional{*condition, *consequent, alternative}});
}

Result<CompentRef> Elaborator::logical_not(const parser::LogicalNot& form,
                                           const semantic::Scope& env, Span span) {
    auto operand = runtime_value(form.operand, env);
    if (!operand)
        return operand.error();
    if (ctx.value_type(operand->id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, span, "logical not requires bool"};

    EntRef falsity{Compctx::boolean(false), span};
    return ctx.add(Expr{Compctx::bool_type, Comparison{Relation::equal, *operand, falsity}});
}

Result<CompentRef> Elaborator::binary_expression(const parser::Binary&  form,
                                                 const semantic::Scope& env) {
    static const std::map<std::string, Relation> relations{
        {"==", Relation::equal},  {"!=", Relation::unequal},    {"<", Relation::less},
        {">", Relation::greater}, {"<=", Relation::less_equal}, {">=", Relation::greater_equal}};
    if (auto it = relations.find(form.op); it != relations.end()) {
        auto lhs = runtime_value(form.lhs, env);
        if (!lhs)
            return lhs.error();
        auto rhs = runtime_value(form.rhs, env);
        if (!rhs)
            return rhs.error();
        auto kind     = ctx.value_type(lhs->id);
        bool equality = it->second == Relation::equal || it->second == Relation::unequal;
        if (kind != ctx.value_type(rhs->id) ||
            !(kind == ValueType::i32 || (kind == ValueType::boolean && equality)))
            return Diag{DiagId::invalid_operation, form.location,
                        "incompatible comparison operands"};
        return ctx.add(Expr{Compctx::bool_type, Comparison{it->second, *lhs, *rhs}});
    }

    auto lhs = integer_operand(form.lhs, env);
    if (!lhs)
        return lhs.error();
    auto rhs = integer_operand(form.rhs, env);
    if (!rhs)
        return rhs.error();
    BinaryOp op;
    switch (form.op.front()) {
        case '+':
            op = BinaryOp::add;
            break;
        case '-':
            op = BinaryOp::subtract;
            break;
        case '*':
            op = BinaryOp::multiply;
            break;
        case '%':
            op = BinaryOp::remainder;
            break;
        case '/':
            op = BinaryOp::divide;
            break;
        default:
            return Diag{DiagId::invalid_operation, form.location, "unsupported operator"};
    }
    return ctx.add(Expr{Compctx::i32_type, BinaryExpr{op, form.location, *lhs, *rhs}});
}
} // namespace islang
