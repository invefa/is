#include "elaborator.hpp"
#include <algorithm>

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

Result<std::optional<CompentRef>> Elaborator::dispatch_operator(std::string_view op,
    const parser::Call& call, const semantic::LexicalScope& env, Span site,
    std::optional<EntRef> receiver) {
    if (constexpr_operators)
        return std::optional<CompentRef>{};
    const auto* binding = env.resolve(op);
    if (!binding)
        return std::optional<CompentRef>{};
    auto id = resolve_name(binding->target, site);
    if (!id)
        return id.error();
    const auto* symbol = std::get_if<Symbol>(&ctx[*id]);
    if (!symbol)
        return std::optional<CompentRef>{};
    auto set = *symbol;
    const auto known_type = [&](parser::ParsentRef ref) -> std::optional<CompentRef> {
        const auto* name = std::get_if<parser::Name>(&parsent[ref].as);
        if (!name)
            return {};
        const auto* binding = (name->builtin ? builtins : env).resolve(name->text);
        if (!binding || !ctx.region_of(binding->target))
            return {};
        return ctx.type_of_value(binding->target);
    };
    std::vector<std::optional<CompentRef>> known;
    if (receiver)
        known.push_back(ctx.type_of_value(receiver->id));
    for (auto input : call.arguments)
        known.push_back(known_type(input));
    const bool variable_arguments = call.inserted || std::ranges::any_of(call.arguments, [&](auto input) {
        return std::holds_alternative<parser::Solve>(parsent[input].as);
    });
    std::erase_if(set.candidates, [&](EntRef candidate) {
        const auto& types = set.operator_parameters.at(candidate.id);
        if (receiver && known.front() && *known.front() != types.front())
            return true;
        if (variable_arguments)
            return false;
        if (known.size() > types.size())
            return true;
        for (std::size_t i = receiver ? 1 : 0; i < known.size(); ++i) {
            if (known[i] && *known[i] != types[i] && !has_type<SumType>(ctx[types[i]]))
                return true;
        }
        return false;
    });
    auto attempt = [&](Elaborator& elab, EntRef candidate, bool checking) {
        std::optional<CompentRef> fn;
        auto result = elab.call_fn(call, env, site, candidate.id, checking,
                                  set.operator_parameters.at(candidate.id), &fn, receiver);
        if (result && !checking)
            elab.record_overload(site, *id, candidate.id, true, fn != candidate.id ? fn : std::nullopt);
        return result;
    };
    if (!variable_arguments && set.candidates.size() == 1) {
        const auto candidate = set.candidates.front();
        const auto& types = set.operator_parameters.at(candidate.id);
        if (std::holds_alternative<Fn>(ctx[candidate.id]) && std::ranges::equal(known, types)) {
            auto result = attempt(*this, candidate, false);
            if (!result)
                return result.error();
            return std::optional{*result};
        }
    }
    bool selected = false;
    auto result = select_overload(set, env, site,
        [&](Elaborator& elab, EntRef candidate, bool checking) {
            selected |= !checking;
            return attempt(elab, candidate, checking);
        });
    if (result)
        return std::optional{*result};
    if (selected || result.error().code != DiagId::no_applicable_overload)
        return result.error();
    return std::optional<CompentRef>{};
}

CompentRef Elaborator::scalar_expression(ScalarIntrinsic op, CompentRef result,
                                        EntRef lhs, EntRef rhs, Span span) {
    if (const auto* relation = std::get_if<Relation>(&op))
        return ctx.add(Expr{result, Comparison{*relation, lhs, rhs}});
    const auto operation = std::get<BinaryOp>(op);
    if (operation == BinaryOp::bit_xor && result == Compctx::bool_type)
        return ctx.add(Expr{result, Comparison{Relation::unequal, lhs, rhs, true}});
    return ctx.add(Expr{result, BinaryExpr{operation, span, lhs, rhs}});
}

Result<CompentRef> Elaborator::scalar_operator(std::string_view op, EntRef lhs, EntRef rhs, Span span,
                                              ScalarIntrinsic comptime, CompentRef result) {
    if (constexpr_operators)
        return scalar_expression(comptime, result, lhs, rhs, span);
    const auto left = *ctx.type_of_value(lhs.id);
    const auto right = *ctx.type_of_value(rhs.id);
    auto selected = ctx.scalar_operator(op, left, right);
    // A shift count keeps its own integer type. Only the intrinsic shift can
    // share the homogeneous declaration with mixed integer counts.
    if (!selected && left != right && (op == "<<" || op == ">>")) {
        auto homogeneous = ctx.scalar_operator(op, left, left);
        if (homogeneous) {
            const auto& fn = std::get<Fn>(ctx[*homogeneous]);
            if (fn.intrinsic && *fn.intrinsic == comptime)
                selected = homogeneous;
        }
    }
    if (!selected)
        return Diag{DiagId::no_applicable_overload, span,
                    "no prelude overload of '" + std::string(op) + "' for these operand types"};
    const auto& fn = std::get<Fn>(ctx[*selected]);
    const auto output = type_as<FnType>(ctx[fn.signature]).result;
    if (fn.intrinsic)
        return scalar_expression(*fn.intrinsic, output, lhs, rhs, span);
    return ctx.add(Expr{output, FnCall{{*selected, span}, {lhs, rhs}}});
}

Result<CompentRef> Elaborator::binary_expression(const parser::Binary& syntax,
                                                 const semantic::LexicalScope& env, bool fold_literals) {
    // Short circuit and entity composition retain their own evaluation rules.
    if (syntax.op != "&&" && syntax.op != "||" && syntax.op != "&" && syntax.op != "|") {
        auto overload = dispatch_operator(syntax.op, {syntax.lhs, {syntax.lhs, syntax.rhs}}, env, syntax.location);
        if (!overload)
            return overload.error();
        if (*overload)
            return **overload;
    }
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
        if (kind != ctx.value_basetype(rhs->id) || !(is_number(kind) || kind == ValueType::character ||
              (is_scalar(kind) && equality)))
            return Diag{DiagId::invalid_operation, syntax.location,
                        "incompatible comparison operands"};
        if (fold_literals && (is_number(kind) || kind == ValueType::character)) {
            const auto* left = std::get_if<Literal>(&ctx[lhs->id]);
            const auto* right = std::get_if<Literal>(&ctx[rhs->id]);
            if (left && right)
                return Compctx::boolean(compare(it->second, std::get<Number>(left->value),
                                               std::get<Number>(right->value)));
        }
        return scalar_operator(syntax.op, *lhs, *rhs, syntax.location, it->second, Compctx::bool_type);
    }

    const bool may_construct_sum = syntax.op == "|";
    const bool may_combine = may_construct_sum || syntax.op == "&";
    auto lhs = may_combine ? resolve_compent(syntax.lhs, env) : runtime_value(syntax.lhs, env);
    if (!lhs)
        return lhs.error();
    auto rhs = may_combine ? resolve_compent(syntax.rhs, env) : runtime_value(syntax.rhs, env);
    if (!rhs)
        return rhs.error();
    if (may_construct_sum) {
        const EntRef operands[]{*lhs, *rhs};
        return elaborate_or(operands, syntax.location);
    }
    if (syntax.op == "&") {
        const auto is_predicate = [&](EntRef value) {
            return std::holds_alternative<Concept>(ctx[value.id]) || std::holds_alternative<Patt>(ctx[value.id]);
        };
        if (is_predicate(*lhs) || is_predicate(*rhs)) {
            if (!is_predicate(*lhs) || !is_predicate(*rhs))
                return Diag{DiagId::invalid_operation, syntax.location, "'&' requires two concepts or patterns"};
            const auto requires_subject = [&](EntRef value) {
                const auto* predicate = std::get_if<Concept>(&ctx[value.id]);
                return !predicate || predicate->subject;
            };
            return ctx.add(Concept{{}, {}, requires_subject(*lhs) || requires_subject(*rhs), {lhs->id, rhs->id}});
        }
        for (auto value : {*lhs, *rhs})
            if (!ctx.type_of_value(value.id))
                return Diag{DiagId::invalid_operation, value.span, "expected runtime value"};
    }
    const auto left = syntax.op == "&" ? read_value(*lhs) : *lhs;
    const auto right = syntax.op == "&" ? read_value(*rhs) : *rhs;
    auto kind = ctx.value_basetype(left.id);
    auto rhs_kind = ctx.value_basetype(right.id);
    bool logical = syntax.op == "&&" || syntax.op == "||";
    if (logical || (kind == ValueType::boolean &&
                    (syntax.op == "&" || syntax.op == "xor"))) {
        if (kind != ValueType::boolean || rhs_kind != ValueType::boolean)
            return Diag{DiagId::invalid_operation, syntax.location, "logical operation requires bool"};
        if (syntax.op == "xor")
            return scalar_operator(syntax.op, left, right, syntax.location, BinaryOp::bit_xor, Compctx::bool_type);
        bool conjunction = syntax.op == "&&" || syntax.op == "&";
        EntRef skipped{Compctx::boolean(!conjunction), syntax.location};
        return ctx.add(Expr{Compctx::bool_type, Conditional{
            left, conjunction ? right : skipped, conjunction ? skipped : right,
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

    if (fold_literals) {
        const auto* a = std::get_if<Literal>(&ctx[left.id]);
        const auto* b = std::get_if<Literal>(&ctx[right.id]);
        // Invalid operands still go through normal elaboration and diagnostics.
        if (a && b && std::holds_alternative<Number>(b->value)) {
            auto calculated = calculate(*op, std::get<Number>(a->value), std::get<Number>(b->value));
            if (const auto* message = std::get_if<std::string>(&calculated))
                return Diag{DiagId::invalid_operation, syntax.location, *message};
            return ctx.intern_literal(std::get<Number>(calculated));
        }
    }
    return scalar_operator(syntax.op, left, right, syntax.location, *op, *ctx.type_of_value(left.id));
}

Result<CompentRef> Elaborator::elaborate_bar_list(parser::ParsentRef ref,
                                                  const parser::BarList& syntax,
                                                  const semantic::LexicalScope& env) {
    std::vector<EntRef> operands;
    operands.reserve(syntax.operands.size());
    for (auto term : syntax.operands) {
        auto value = resolve_compent(term, env);
        if (!value)
            return value.error();
        operands.push_back(*value);
    }
    const auto& node = parsent[ref];
    auto result = elaborate_or(operands, node.operators.front());
    if (trace && result && ctx.type_of_value(*result))
        trace->bitwise_lists.insert(ref);
    return result;
}

Result<CompentRef> Elaborator::elaborate_or(std::span<const EntRef> operands, Span location) {
    const auto is_predicate = [&](EntRef value) {
        return std::holds_alternative<Concept>(ctx[value.id]) || std::holds_alternative<Patt>(ctx[value.id]);
    };
    if (std::ranges::any_of(operands, is_predicate)) {
        if (!std::ranges::all_of(operands, is_predicate))
            return Diag{DiagId::invalid_operation, location, "'|' requires concepts or patterns on both sides"};
        Patt choice{.op = PattOp::either};
        for (auto operand : operands) {
            if (std::holds_alternative<Patt>(ctx[operand.id]))
                choice.parts.push_back(operand.id);
            else
                choice.parts.push_back(ctx.add(Patt{.op = PattOp::predicate, .operand = operand.id}));
        }
        return ctx.add(std::move(choice));
    }
    std::vector<CompentRef> types;
    for (auto operand : operands) {
        auto id = operand.id;
        if (const auto* proto = std::get_if<FnProto>(&ctx[id]))
            id = proto->signature;
        if (ctx.is_type(id))
            types.push_back(id);
    }
    if (!types.empty()) {
        if (types.size() != operands.size())
            return Diag{DiagId::invalid_operation, location, "'|' requires two types to construct a sum"};
        return ctx.intern_sum(types);
    }
    const auto first = operands.front();
    const auto kind = ctx.value_basetype(first.id);
    auto value = read_value(first);
    for (auto operand : operands) {
        if (!ctx.type_of_value(operand.id))
            return Diag{DiagId::invalid_operation, location, "expected runtime value"};
    }
    if (kind != ValueType::boolean && !is_integer(kind))
        return Diag{DiagId::invalid_operation, location, "bit operation requires integers"};
    for (auto operand : operands.subspan(1)) {
        auto rhs = read_value(operand);
        const auto rhs_kind = ctx.value_basetype(operand.id);
        if (kind == ValueType::boolean) {
            if (rhs_kind != ValueType::boolean)
                return Diag{DiagId::invalid_operation, location, "logical operation requires bool"};
            EntRef truth{Compctx::boolean(true), location};
            value.id = ctx.add(Expr{Compctx::bool_type, Conditional{
                value, truth, rhs, LogicalOperator::bit_or}});
        } else {
            if (!is_integer(rhs_kind))
                return Diag{DiagId::invalid_operation, location, "bit operation requires integers"};
            if (rhs_kind != kind)
                return Diag{DiagId::invalid_operation, rhs.span, "arithmetic operand types differ"};
            auto result = scalar_operator("|", value, rhs, location, BinaryOp::bit_or, ctx.basetype(kind));
            if (!result)
                return result.error();
            value.id = *result;
        }
        value.span.end = rhs.span.end;
    }
    return value.id;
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
            has_type<Struct>(ctx[*ctx.type_of_value(*receiver)]))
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
