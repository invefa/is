#include "elaborator.hpp"

namespace islang {

Result<EntityId> Elaborator::conditional(const syntax::Conditional& form, const Environment& env,
                                         SourceSpan span) {
    auto condition = runtime_value(form.condition, env);
    if (!condition)
        return condition.error();
    if (entities.value_kind(condition->id) != ValueKind::boolean)
        return Diagnostic{DiagnosticCode::invalid_operation, condition->span,
                          "expected bool condition"};

    // Both arms must type-check, even when the condition is known at compile time.
    auto consequent = runtime_value(form.consequent, env);
    if (!consequent)
        return consequent.error();

    ValueUse alternative{Entities::unit, span};
    if (form.alternative) {
        auto value = runtime_value(*form.alternative, env);
        if (!value)
            return value.error();
        alternative = *value;
    }

    if (entities.value_kind(consequent->id) != entities.value_kind(alternative.id))
        return Diagnostic{DiagnosticCode::invalid_operation, span,
                          "conditional branch type mismatch"};
    return entities.add(Conditional{*condition, *consequent, alternative});
}

Result<EntityId> Elaborator::binary_expression(const syntax::Binary& form, const Environment& env) {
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
        auto kind     = entities.value_kind(lhs->id);
        bool equality = it->second == Relation::equal || it->second == Relation::unequal;
        if (kind != entities.value_kind(rhs->id) ||
            !(kind == ValueKind::i32 || (kind == ValueKind::boolean && equality)))
            return Diagnostic{DiagnosticCode::invalid_operation, form.location,
                              "incompatible comparison operands"};
        return entities.add(Comparison{it->second, *lhs, *rhs});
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
            return Diagnostic{DiagnosticCode::invalid_operation, form.location,
                              "unsupported operator"};
    }
    return entities.add(BinaryExpr{op, form.location, *lhs, *rhs});
}
} // namespace islang
