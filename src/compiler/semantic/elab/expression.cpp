#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"

namespace islang {

Result<CompentRef> Elaborator::conditional(const parser::Conditional& form,
                                           const semantic::Scope& env, Span span,
                                           std::optional<CompentRef> expected) {
    auto condition = runtime_value(form.condition, env);
    if (!condition)
        return condition.error();
    if (ctx.value_type(condition->id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, condition->span,
                    "expected bool condition, found " + ctx.describe_type(*ctx.type_of_value(condition->id))};

    // Both arms must type-check, even when the condition is known at compile time.
    auto consequent = runtime_value(form.consequent, env, expected);
    if (!consequent)
        return consequent.error();

    EntRef alternative{Compctx::unit, span};
    if (form.alternative) {
        auto value = runtime_value(*form.alternative, env, expected);
        if (!value)
            return value.error();
        alternative = *value;
    }
    if (!form.alternative && expected && std::holds_alternative<Sum>(ctx[*expected])) {
        auto value = inject_sum(alternative, *expected);
        if (!value)
            return value.error();
        alternative = *value;
    }

    auto then_type = *ctx.type_of_value(consequent->id);
    auto else_type = *ctx.type_of_value(alternative.id);
    if (then_type != else_type && then_type != Compctx::never_type &&
        else_type != Compctx::never_type) {
        if (!form.alternative)
            return type_mismatch(consequent->span, "if without else must produce ()",
                                 Compctx::unit, then_type);
        auto error = type_mismatch(alternative.span, "conditional branch type mismatch",
                                   then_type, else_type);
        error.notes.push_back({consequent->span, "the first branch produces " + ctx.describe_type(then_type)});
        return error;
    }
    auto type = then_type == Compctx::never_type ? else_type : then_type;
    return ctx.add(Expr{type, Conditional{*condition, *consequent, alternative}});
}

Status Elaborator::bind_exit_label(semantic::ExitTarget& target,
                                  std::optional<parser::ParsentRef> label,
                                  const semantic::Scope& env) {
    if (!label)
        return std::monostate{};
    auto compent = elaborate_compent(*label, env, Access::direct);
    if (!compent)
        return compent.error();
    if (!std::holds_alternative<Name>(ctx[*compent]))
        return Diag{DiagId::invalid_operation, parsent[*label].span, "control label requires a name entity"};
    const auto& spelling = std::get<Name>(ctx[*compent]).spelling;
    for (auto scope = &env; scope; scope = scope->parent) {
        const auto* enclosing = scope->exit_target;
        if (enclosing && enclosing->kind == ExitKind::return_)
            break;
        if (enclosing && enclosing->comptime == target.comptime && enclosing->label &&
            std::get<Name>(ctx[*enclosing->label]).spelling == spelling)
            return Diag{DiagId::duplicate_binding, parsent[*label].span,
                        "control label '" + spelling + "' is already active"};
    }
    target.label = *compent;
    const auto& syntax = parsent[*label];
    auto retained = std::get_if<parser::Retain>(&syntax.as);
    target.label_span = retained ? parsent[retained->operand].span : parsent[*label].span;
    record(*target.label_span, *compent, OccurrenceRole::binding);
    return std::monostate{};
}

Result<semantic::ExitTarget*> Elaborator::find_exit_label(parser::ParsentRef label,
                                                         const semantic::Scope& env,
                                                         bool comptime) {
    auto compent = elaborate_compent(label, env, Access::direct);
    if (!compent)
        return compent.error();
    const auto* name = std::get_if<Name>(&ctx[*compent]);
    if (!name)
        return Diag{DiagId::invalid_operation, parsent[label].span, "control label requires a name entity"};
    bool different_stage = false;
    for (auto scope = &env; scope; scope = scope->parent) {
        auto target = scope->exit_target;
        if (target && target->kind == ExitKind::return_)
            break;
        if (!target || !target->label)
            continue;
        if (std::get<Name>(ctx[*target->label]).spelling != name->spelling)
            continue;
        if (target->comptime != comptime) {
            different_stage = true;
            continue;
        }
        const auto& syntax = parsent[label];
        auto retained = std::get_if<parser::Retain>(&syntax.as);
        auto reference = retained ? parsent[retained->operand].span : parsent[label].span;
        record(reference, *target->label, OccurrenceRole::reference, target->label_span);
        return target;
    }
    if (different_stage)
        return Diag{DiagId::runtime_dependency, parsent[label].span,
                    "control label targets a different execution stage"};
    return Diag{DiagId::invalid_operation, parsent[label].span, "unknown control label '" + name->spelling + "'"};
}

Result<CompentRef> Elaborator::elaborate_exit(const parser::Exit& form, const semantic::Scope& env,
                                              Span span) {
    auto                  kind   = form.kind == ExitKind::continue_ ? ExitKind::break_ : form.kind;
    semantic::ExitTarget* target = nullptr;
    if (form.label) {
        auto labeled = find_exit_label(*form.label, env);
        if (!labeled)
            return labeled.error();
        target = *labeled;
        if (kind == ExitKind::break_ && target->kind != ExitKind::break_)
            return Diag{DiagId::invalid_operation, span, "break and continue labels must mark a loop"};
    }
    bool reachable = true;
    for (auto scope = &env; scope; scope = scope->parent) {
        reachable &= !scope->unreachable;
        if (!scope->exit_target || scope->exit_target->comptime)
            continue;
        if (form.label ? scope->exit_target == target : scope->exit_target->kind == kind) {
            target = scope->exit_target;
            break;
        }
        if (scope->exit_target->kind == ExitKind::return_)
            break;
    }
    if (!target)
        return Diag{DiagId::invalid_operation, span, "control transfer has no enclosing target"};

    EntRef result{Compctx::unit, span};
    auto expected = target->type ? target->type : target->expected;
    if (form.value) {
        auto value = runtime_value(*form.value, env, expected);
        if (!value)
            return value.error();
        result = *value;
    } else if (form.kind != ExitKind::continue_ && expected &&
               std::holds_alternative<Sum>(ctx[*expected])) {
        auto value = inject_sum(result, *expected);
        if (!value)
            return value.error();
        result = *value;
    }

    auto type = *ctx.type_of_value(result.id);
    if (reachable && form.kind != ExitKind::continue_ && type != Compctx::never_type) {
        if (target->type && target->type != type)
            return Diag{DiagId::invalid_operation, result.span,
                        "control transfer result type mismatch"};
        if (!target->type)
            target->first_result = result.span;
        target->type = type;
    }
    target->used |= reachable;
    const auto transfer = form.kind == ExitKind::done ? target->kind : form.kind;
    return ctx.add(Expr{Compctx::never_type, Exit{transfer, target->id, result}});
}

Result<CompentRef> Elaborator::elaborate_while(const parser::While&   form,
                                               const semantic::Scope& env, Span span) {
    std::optional<EntRef> condition;
    if (form.condition) {
        auto value = runtime_value(*form.condition, env);
        if (!value)
            return value.error();
        if (ctx.value_type(value->id) != ValueType::boolean)
            return Diag{DiagId::invalid_operation, value->span, "expected bool condition"};
        condition = *value;
    }

    EntRef alternative{Compctx::unit, span};
    if (form.alternative) {
        auto value = runtime_value(*form.alternative, env);
        if (!value)
            return value.error();
        alternative = *value;
    }
    auto                 normal_type = *ctx.type_of_value(alternative.id);
    semantic::ExitTarget target{ExitKind::break_, ExitId{next_exit++}, {}};
    if (condition && normal_type != Compctx::never_type)
        target.type = normal_type;
    if (auto status = bind_exit_label(target, form.label, env); !status)
        return status.error();
    semantic::Scope local{&env, {}, &target};
    auto            repeated = runtime_value(form.body, local);
    if (!repeated)
        return repeated.error();
    auto type = target.type.value_or(Compctx::never_type);
    auto id   = target.used ? std::optional{target.id} : std::nullopt;
    return ctx.add(Expr{type, While{condition, *repeated, alternative, id}});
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
        if (kind != ctx.value_type(rhs->id) || !(is_number(kind) || (is_scalar(kind) && equality)))
            return Diag{DiagId::invalid_operation, form.location,
                        "incompatible comparison operands"};
        return ctx.add(Expr{Compctx::bool_type, Comparison{it->second, *lhs, *rhs}});
    }

    const bool may_construct_sum = form.op == "|";
    auto lhs = may_construct_sum ? use(form.lhs, env) : runtime_value(form.lhs, env);
    if (!lhs)
        return lhs.error();
    auto rhs = may_construct_sum ? use(form.rhs, env) : runtime_value(form.rhs, env);
    if (!rhs)
        return rhs.error();
    if (may_construct_sum) {
        auto left = lhs->id;
        auto right = rhs->id;
        if (auto proto = std::get_if<FnProto>(&ctx[left]))
            left = proto->signature;
        if (auto proto = std::get_if<FnProto>(&ctx[right]))
            right = proto->signature;
        if (ctx.is_type(left) && ctx.is_type(right))
            return ctx.intern_sum(left, right);
        if (ctx.is_type(left) || ctx.is_type(right))
            return Diag{DiagId::invalid_operation, form.location,
                        "'|' requires two types to construct a sum"};
        if (ctx.value_type(lhs->id) == ValueType::unavailable ||
            ctx.value_type(rhs->id) == ValueType::unavailable)
            return Diag{DiagId::invalid_operation, form.location, "expected runtime value"};
        lhs = as_value(*lhs);
        rhs = as_value(*rhs);
    }
    auto kind = ctx.value_type(lhs->id);
    auto rhs_kind = ctx.value_type(rhs->id);
    bool logical = form.op == "&&" || form.op == "||";
    if (logical || (kind == ValueType::boolean &&
                    (form.op == "&" || form.op == "|" || form.op == "xor"))) {
        if (kind != ValueType::boolean || rhs_kind != ValueType::boolean)
            return Diag{DiagId::invalid_operation, form.location, "logical operation requires bool"};
        if (form.op == "xor")
            return ctx.add(Expr{Compctx::bool_type, Comparison{Relation::unequal, *lhs, *rhs, true}});
        bool conjunction = form.op == "&&" || form.op == "&";
        EntRef skipped{Compctx::boolean(!conjunction), form.location};
        return ctx.add(Expr{Compctx::bool_type, Conditional{
            *lhs, conjunction ? *rhs : skipped, conjunction ? skipped : *rhs,
            logical_operator(form.op)}});
    }

    auto op = binary_op(form.op);
    if (!op)
        return Diag{DiagId::invalid_operation, form.location, "unsupported operator"};
    if (bitwise(*op) && (!is_integer(kind) || !is_integer(rhs_kind)))
        return Diag{DiagId::invalid_operation, form.location, "bit operation requires integers"};
    if (!is_number(kind))
        return Diag{DiagId::invalid_operation, lhs->span, "expected numeric operand"};
    if (!shifting(*op) && kind != rhs_kind)
        return Diag{DiagId::invalid_operation, rhs->span, "arithmetic operand types differ"};

    return ctx.add(Expr{*ctx.type_of_value(lhs->id), BinaryExpr{*op, form.location, *lhs, *rhs}});
}

Result<CompentRef> Elaborator::unary_expression(const parser::Unary& form,
                                                 const semantic::Scope& env, Span span) {
    auto operand = runtime_value(form.operand, env);
    if (!operand)
        return operand.error();
    auto type = ctx.value_type(operand->id);
    if (form.op == "~" && !is_integer(type))
        return Diag{DiagId::invalid_operation, span, "bit complement requires an integer"};
    if (!is_number(type))
        return Diag{DiagId::invalid_operation, span, "expected numeric operand"};
    if (form.op == "+")
        return operand->id;

    auto op = BinaryOp::subtract;
    EntRef constant{ctx.intern_literal(Number{type, 0}), span};
    if (form.op == "~") {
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
    if (!ctx.storage_root(target.id))
        return Diag{DiagId::invalid_operation, target.span, "update requires a region"};
    if (!ctx.writable(target.id))
        return Diag{DiagId::invalid_operation, target.span, "cannot modify immutable region"};
    auto type = ctx.value_type(target.id);
    auto operand_type = ctx.value_type(operand.id);
    if (bitwise(op) && (!is_integer(type) || !is_integer(operand_type)))
        return Diag{DiagId::invalid_operation, span, "bit operation requires integers"};
    if (!is_number(type) || (!shifting(op) && type != operand_type))
        return Diag{DiagId::invalid_operation, span, "incompatible update operands"};
    return ctx.add(Expr{ctx.basetype(type), Update{op, target, operand, old_value}});
}

Result<CompentRef> Elaborator::elaborate_update(const parser::Update& form,
                                                 const semantic::Scope& env, Span span) {
    auto target = use(form.operand, env);
    if (!target)
        return target.error();
    if (auto receiver = env.construction_subject(); receiver && ctx.storage_root(target->id) == receiver &&
        std::holds_alternative<Struct>(ctx[*ctx.type_of_value(*receiver)]))
        return Diag{DiagId::invalid_operation, target->span,
                    "increment or decrement requires a writable, initialized region"};
    auto type = ctx.value_type(target->id);
    if (!is_number(type))
        return Diag{DiagId::invalid_operation, target->span, "increment or decrement requires a number"};
    EntRef one{ctx.intern_literal(*parse_number("1", type)), span};
    return update(*target, one, form.increment ? BinaryOp::add : BinaryOp::subtract,
                  !form.prefix, span);
}

Result<CompentRef> Elaborator::constexpr_comparison(const parser::Binary& binary,
                                                     const semantic::Scope& env) {
    auto lhs = use(binary.lhs, env);
    if (!lhs)
        return lhs.error();
    auto rhs = use(binary.rhs, env);
    if (!rhs)
        return rhs.error();

    bool equality = binary.op == "==";
    bool types    = ctx.is_type(lhs->id) && ctx.is_type(rhs->id);
    bool places   = ctx.region_of(lhs->id) && ctx.region_of(rhs->id);
    bool names    = std::holds_alternative<Name>(ctx[lhs->id]) &&
                    std::holds_alternative<Name>(ctx[rhs->id]);
    if (types || places || names)
        return Compctx::boolean((lhs->id == rhs->id) == equality);

    auto kind = ctx.value_type(lhs->id);
    if (!is_scalar(kind) || kind != ctx.value_type(rhs->id))
        return Diag{DiagId::invalid_operation, binary.location, "incompatible comparison operands"};
    return ctx.add(Expr{Compctx::bool_type, Comparison{equality ? Relation::equal : Relation::unequal,
                                                      as_value(*lhs), as_value(*rhs)}});
}

Result<CompentRef> Elaborator::elaborate_constexpr(parser::ParsentRef ref,
                                                   const semantic::Scope& env) {
    const auto& node = parsent[ref];
    if (auto group = std::get_if<parser::Group>(&node.as); group && group->inner) {
        auto result = elaborate_constexpr(*group->inner, env);
        if (result)
            record(node.span, *result, OccurrenceRole::expression);
        return result;
    }
    if (auto branch = std::get_if<parser::Conditional>(&node.as); branch && branch->block_arms) {
        auto result = construct_expression(ref, env, Construction::constscope, ConstructUse::compent);
        if (!result)
            return result.error();
        return result->compent;
    } else if (branch) {
        auto condition = elaborate_constexpr(branch->condition, env);
        if (!condition)
            return condition.error();
        if (*condition != Compctx::boolean(true) && *condition != Compctx::boolean(false))
            return Diag{DiagId::invalid_operation, parsent[branch->condition].span,
                        "expected bool condition"};
        auto selected = *condition == Compctx::boolean(true)
            ? std::optional{branch->consequent} : branch->alternative;
        if (!selected)
            return Compctx::unit;
        auto ref = *selected;
        while (auto group = std::get_if<parser::Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        auto value = use(ref, env);
        if (!value)
            return value.error();
        if (std::holds_alternative<Scope>(ctx[value->id]) || !ctx.type_of_value(value->id))
            return value->id;
        return eval_constant(as_value(*value));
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

    auto operand = use(ref, env);
    if (!operand)
        return operand.error();
    if (!ctx.type_of_value(operand->id))
        return operand->id;
    return eval_constant(as_value(*operand));
}

} // namespace islang
