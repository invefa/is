#include "eval.hpp"

namespace islang {
namespace {
using Constant = std::variant<std::monostate, std::int32_t, std::int64_t, bool, std::string>;

struct Outcome {
    Constant              value;
    std::optional<ExitId> target;
    ExitKind              kind{};
};

struct Frame {
    std::map<CompentRef, std::optional<Constant>> slots;
    Frame*                                        parent{};

    std::optional<Constant>* slot(CompentRef id) {
        for (auto frame = this; frame; frame = frame->parent) {
            auto it = frame->slots.find(id);
            if (it != frame->slots.end())
                return &it->second;
        }
        return nullptr;
    }
};

class Evaluator {
    const Compctx& ctx;
    std::size_t    remaining_steps = 100'000;
    std::size_t    call_depth{};

    static constexpr std::size_t max_call_depth = 256;

    static Diag error(Span span, std::string message) {
        return {DiagId::invalid_operation, span, std::move(message)};
    }

    Result<Outcome> execute_block(const SemTree& scope, Frame& outer) {
        Frame local{{}, &outer};
        for (const auto& stmt : scope.statements) {
            if (auto decl = std::get_if<Declare>(&stmt)) {
                auto& slot = local.slots[decl->region.id];
                if (decl->initial) {
                    auto value = eval(*decl->initial, local);
                    if (!value || value->target)
                        return value;
                    slot = value->value;
                }
            } else if (auto assign = std::get_if<Assign>(&stmt)) {
                auto slot = local.slot(assign->target.id);
                if (!slot)
                    return error(assign->target.span,
                                 "cannot write runtime region at compile time");
                if (*slot && !ctx.writable(assign->target.id))
                    return error(assign->target.span, "cannot modify immutable region");
                auto value = eval(assign->source, local);
                if (!value || value->target)
                    return value;
                *slot = value->value;
            } else {
                auto value = eval(std::get<DoStmt>(stmt).value, local);
                if (!value || value->target)
                    return value;
            }
        }
        if (scope.tail)
            return eval(*scope.tail, local);
        return Outcome{};
    }

    Result<Outcome> block(const SemTree& scope, Frame& outer) {
        auto outcome = execute_block(scope, outer);
        if (scope.done_target && outcome && outcome->target == scope.done_target)
            return Outcome{outcome->value};
        return outcome;
    }

    Result<Outcome> eval_expr(const ExprAs& as, Span span, Frame& frame) {
        if (auto branch = std::get_if<Conditional>(&as)) {
            auto condition = eval(branch->condition, frame);
            if (!condition || condition->target)
                return condition;
            return eval(std::get<bool>(condition->value) ? branch->consequent : branch->alternative,
                        frame);
        }
        if (auto assertion = std::get_if<Assert>(&as)) {
            auto condition = eval(assertion->condition, frame);
            if (!condition || condition->target)
                return condition;
            if (!std::get<bool>(condition->value))
                return error(span, "assertion failed");
            return Outcome{};
        }
        if (auto exit = std::get_if<Exit>(&as)) {
            auto outcome = eval(exit->value, frame);
            if (!outcome || outcome->target)
                return outcome;
            return Outcome{outcome->value, exit->target, exit->kind};
        }
        if (auto loop = std::get_if<While>(&as)) {
            for (;;) {
                if (loop->condition) {
                    auto condition = eval(*loop->condition, frame);
                    if (!condition || condition->target)
                        return condition;
                    if (!std::get<bool>(condition->value))
                        return eval(loop->alternative, frame);
                }
                auto result = eval(loop->body, frame);
                if (!result)
                    return result.error();
                if (result->target) {
                    if (result->target != loop->target)
                        return result;
                    if (result->kind == ExitKind::break_)
                        return Outcome{result->value};
                }
            }
        }
        if (auto comparison = std::get_if<Comparison>(&as)) {
            auto lhs = eval(comparison->lhs, frame);
            if (!lhs || lhs->target)
                return lhs;
            auto rhs = eval(comparison->rhs, frame);
            if (!rhs || rhs->target)
                return rhs;
            if (auto str = std::get_if<std::string>(&lhs->value)) {
                bool equal = *str == std::get<std::string>(rhs->value);
                return Outcome{Constant{comparison->relation == Relation::equal ? equal : !equal}};
            }
            if (auto truth = std::get_if<bool>(&lhs->value))
                return Outcome{
                    Constant{compare(comparison->relation, *truth, std::get<bool>(rhs->value))}};
            if (auto wide = std::get_if<std::int64_t>(&lhs->value))
                return Outcome{Constant{
                    compare(comparison->relation, *wide, std::get<std::int64_t>(rhs->value))}};
            return Outcome{
                Constant{compare(comparison->relation, std::get<std::int32_t>(lhs->value),
                                 std::get<std::int32_t>(rhs->value))}};
        }
        if (auto read = std::get_if<Read>(&as)) {
            auto slot = frame.slot(read->region);
            if (!slot)
                return error(span, "expected a compile-time constant");
            if (!*slot)
                return error(span, "read of uninitialized region");
            return Outcome{Constant{**slot}};
        }
        if (auto expr = std::get_if<BinaryExpr>(&as)) {
            auto lhs = eval(expr->lhs, frame);
            if (!lhs || lhs->target)
                return lhs;
            auto rhs = eval(expr->rhs, frame);
            if (!rhs || rhs->target)
                return rhs;

            auto arithmetic = [&](auto left) -> Result<Outcome> {
                auto result = calculate(expr->op, left, std::get<decltype(left)>(rhs->value));
                if (auto message = std::get_if<const char*>(&result))
                    return error(expr->location, *message);
                return Outcome{Constant{std::get<decltype(left)>(result)}};
            };
            if (auto wide = std::get_if<std::int64_t>(&lhs->value))
                return arithmetic(*wide);
            return arithmetic(std::get<std::int32_t>(lhs->value));
        }
        if (auto call = std::get_if<FnCall>(&as)) {
            const auto& fn = std::get<Fn>(ctx[call->fn]);
            if (!fn.body)
                return error(span, "compile-time call requires a completed fn body");

            Frame invocation;
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                auto value = eval(call->arguments[i], frame);
                if (!value || value->target)
                    return value;
                invocation.slots.emplace(fn.parameters[i], value->value);
            }
            if (call_depth >= max_call_depth)
                return error(span, "compile-time call depth limit exceeded");

            ++call_depth;
            auto result = eval(*fn.body, invocation);
            --call_depth;

            if (result && result->target) {
                if (result->target != fn.return_target)
                    return error(span, "control transfer has no active target in this fn");
                return Outcome{result->value};
            }
            return result;
        }
        return error(span, "expected a compile-time expression");
    }

public:
    explicit Evaluator(const Compctx& store) : ctx(store) {}

    Result<Outcome> eval(EntRef use, Frame& frame) {
        if (remaining_steps == 0)
            return error(use.span, "compile-time evaluation step limit exceeded");
        --remaining_steps;

        const auto& entity = ctx[use.id];
        if (auto literal = std::get_if<Literal>(&entity))
            return std::visit([](auto value) { return Outcome{Constant{value}}; }, literal->value);
        if (std::holds_alternative<Unit>(entity))
            return Outcome{};
        if (auto scope = std::get_if<Scope>(&entity))
            return block(scope->body, frame);
        if (auto expr = std::get_if<Expr>(&entity))
            return eval_expr(expr->as, use.span, frame);
        return error(use.span, "expected a compile-time constant");
    }
};
} // namespace

Result<CompentRef> evaluate(EntRef use, Compctx& ctx) {
    Frame frame;
    auto  value = Evaluator(ctx).eval(use, frame);
    if (!value)
        return value.error();
    if (value->target)
        return Diag{DiagId::invalid_operation, use.span,
                    "control transfer escapes compile-time evaluation"};
    if (auto n = std::get_if<std::int32_t>(&value->value))
        return ctx.intern_literal(*n);
    if (auto n = std::get_if<std::int64_t>(&value->value))
        return ctx.intern_literal(*n);
    if (auto str = std::get_if<std::string>(&value->value))
        return ctx.intern_literal(*str);
    if (auto truth = std::get_if<bool>(&value->value))
        return Compctx::boolean(*truth);
    return Compctx::unit;
}
} // namespace islang
