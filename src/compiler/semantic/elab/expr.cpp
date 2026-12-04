#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"

namespace islang {
Result<CompentRef> Elaborator::logical_not(const parser::LogicalNot& syntax,
                                           const semantic::LexicalScope& env, Span span) {
    auto operand = runtime_value(syntax.operand, env);
    if (!operand)
        return operand.error();
    if (ctx.value_basetype(operand->id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, span, "logical not requires bool"};

    EntRef falsity{Compctx::boolean(false), span};
    return ctx.add(Expr{Compctx::bool_type, Comparison{Relation::equal, *operand, falsity}});
}

Result<CompentRef> Elaborator::binary_expression(const parser::Binary&  syntax,
                                                 const semantic::LexicalScope& env) {
    static const std::map<std::string, Relation> relations{
        {"==", Relation::equal},  {"!=", Relation::unequal},    {"<", Relation::less},
        {">", Relation::greater}, {"<=", Relation::less_equal}, {">=", Relation::greater_equal}};
    if (auto it = relations.find(syntax.op); it != relations.end()) {
        auto lhs = runtime_value(syntax.lhs, env);
        if (!lhs)
            return lhs.error();
        auto rhs = runtime_value(syntax.rhs, env);
        if (!rhs)
            return rhs.error();
        auto kind     = ctx.value_basetype(lhs->id);
        bool equality = it->second == Relation::equal || it->second == Relation::unequal;
        if (kind != ctx.value_basetype(rhs->id) || !(is_number(kind) || (is_scalar(kind) && equality)))
            return Diag{DiagId::invalid_operation, syntax.location,
                        "incompatible comparison operands"};
        return ctx.add(Expr{Compctx::bool_type, Comparison{it->second, *lhs, *rhs}});
    }

    const bool may_construct_sum = syntax.op == "|";
    auto lhs = may_construct_sum ? resolve_compent(syntax.lhs, env) : runtime_value(syntax.lhs, env);
    if (!lhs)
        return lhs.error();
    auto rhs = may_construct_sum ? resolve_compent(syntax.rhs, env) : runtime_value(syntax.rhs, env);
    if (!rhs)
        return rhs.error();
    if (may_construct_sum) {
        auto left = lhs->id;
        auto right = rhs->id;
        if (auto proto = std::get_if<FnProto>(&ctx[left]))
            left = proto->signature;
        if (auto proto = std::get_if<FnProto>(&ctx[right]))
            right = proto->signature;
        if (ctx.is_type(left) && ctx.is_type(right)) {
            const CompentRef alternatives[]{left, right};
            return ctx.intern_sum(alternatives);
        }
        if (ctx.is_type(left) || ctx.is_type(right))
            return Diag{DiagId::invalid_operation, syntax.location,
                        "'|' requires two types to construct a sum"};
        if (isvm::value_representation(lhs->id, ctx) == ValueType::unavailable ||
            isvm::value_representation(rhs->id, ctx) == ValueType::unavailable)
            return Diag{DiagId::invalid_operation, syntax.location, "expected runtime value"};
        lhs = read_value(*lhs);
        rhs = read_value(*rhs);
    }
    auto kind = ctx.value_basetype(lhs->id);
    auto rhs_kind = ctx.value_basetype(rhs->id);
    bool logical = syntax.op == "&&" || syntax.op == "||";
    if (logical || (kind == ValueType::boolean &&
                    (syntax.op == "&" || syntax.op == "|" || syntax.op == "xor"))) {
        if (kind != ValueType::boolean || rhs_kind != ValueType::boolean)
            return Diag{DiagId::invalid_operation, syntax.location, "logical operation requires bool"};
        if (syntax.op == "xor")
            return ctx.add(Expr{Compctx::bool_type, Comparison{Relation::unequal, *lhs, *rhs, true}});
        bool conjunction = syntax.op == "&&" || syntax.op == "&";
        EntRef skipped{Compctx::boolean(!conjunction), syntax.location};
        return ctx.add(Expr{Compctx::bool_type, Conditional{
            *lhs, conjunction ? *rhs : skipped, conjunction ? skipped : *rhs,
            logical_operator(syntax.op)}});
    }

    auto op = binary_op(syntax.op);
    if (!op)
        return Diag{DiagId::invalid_operation, syntax.location, "unsupported operator"};
    if (bitwise(*op) && (!is_integer(kind) || !is_integer(rhs_kind)))
        return Diag{DiagId::invalid_operation, syntax.location, "bit operation requires integers"};
    if (!is_number(kind))
        return Diag{DiagId::invalid_operation, lhs->span, "expected numeric operand"};
    if (!shifting(*op) && kind != rhs_kind)
        return Diag{DiagId::invalid_operation, rhs->span, "arithmetic operand types differ"};

    return ctx.add(Expr{*ctx.type_of_value(lhs->id), BinaryExpr{*op, syntax.location, *lhs, *rhs}});
}

Result<CompentRef> Elaborator::unary_expression(const parser::Unary& syntax,
                                                 const semantic::LexicalScope& env, Span span) {
    auto operand = runtime_value(syntax.operand, env);
    if (!operand)
        return operand.error();
    auto type = ctx.value_basetype(operand->id);
    if (syntax.op == "~" && !is_integer(type))
        return Diag{DiagId::invalid_operation, span, "bit complement requires an integer"};
    if (!is_number(type))
        return Diag{DiagId::invalid_operation, span, "expected numeric operand"};
    if (syntax.op == "+")
        return operand->id;

    auto op = BinaryOp::subtract;
    EntRef constant{ctx.intern_literal(Number{type, 0}), span};
    if (syntax.op == "~") {
        op = BinaryOp::bit_xor;
        constant.id = ctx.intern_literal(Number{type, std::uint64_t(-1)});
    } else if (is_float(type)) {
        op = BinaryOp::multiply;
        constant.id = ctx.intern_literal(*parse_number("-1", type));
    }
    return ctx.add(Expr{ctx.basetype(type), BinaryExpr{op, span, constant, *operand}});
}

Result<CompentRef> Elaborator::update(EntRef target, EntRef operand, BinaryOp op, bool old_value,
                                      Span span) {
    const auto place = ctx.place_of(target.id);
    if (!place)
        return Diag{DiagId::invalid_operation, target.span, "update requires a region"};
    if (!place->may_write())
        return Diag{DiagId::invalid_operation, target.span, "cannot modify immutable region"};
    auto type = ctx.value_basetype(target.id);
    auto operand_type = ctx.value_basetype(operand.id);
    if (bitwise(op) && (!is_integer(type) || !is_integer(operand_type)))
        return Diag{DiagId::invalid_operation, span, "bit operation requires integers"};
    if (!is_number(type) || (!shifting(op) && type != operand_type))
        return Diag{DiagId::invalid_operation, span, "incompatible update operands"};
    return ctx.add(Expr{ctx.basetype(type), Update{op, target, operand, old_value}});
}

Result<CompentRef> Elaborator::elaborate_update(const parser::Update& syntax,
                                                 const semantic::LexicalScope& env, Span span) {
    auto target = resolve_compent(syntax.operand, env);
    if (!target)
        return target.error();
    if (auto receiver = env.construction_subject()) {
        const auto place = ctx.place_of(target->id);
        if (place && place->root == receiver &&
            std::holds_alternative<Struct>(ctx[*ctx.type_of_value(*receiver)]))
            return Diag{DiagId::invalid_operation, target->span,
                        "increment or decrement requires a writable, initialized region"};
    }
    auto type = ctx.value_basetype(target->id);
    if (!is_number(type))
        return Diag{DiagId::invalid_operation, target->span, "increment or decrement requires a number"};
    EntRef one{ctx.intern_literal(*parse_number("1", type)), span};
    return update(*target, one, syntax.increment ? BinaryOp::add : BinaryOp::subtract,
                  !syntax.prefix, span);
}
} // namespace islang
