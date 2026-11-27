#include "eval.hpp"

namespace islang {
namespace {
using Constant = std::variant<std::monostate, std::int32_t, bool>;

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

    Result<std::int32_t> integer(EntRef use, Frame& frame) {
        auto value = eval(use, frame);
        if (!value)
            return value.error();
        if (auto n = std::get_if<std::int32_t>(&*value))
            return *n;
        return error(use.span, "expected i32 constant");
    }

    Result<Constant> block(const SemTree& scope, Frame& outer) {
        Frame local{{}, &outer};
        for (const auto& stmt : scope.statements) {
            if (auto decl = std::get_if<Declare>(&stmt)) {
                const auto& region = std::get<Region>(ctx[decl->region.id]);
                auto&       slot   = local.slots[decl->region.id];
                if (region.initial) {
                    auto value = eval(*region.initial, local);
                    if (!value)
                        return value.error();
                    slot = *value;
                }
            } else if (auto assign = std::get_if<Assign>(&stmt)) {
                auto slot = local.slot(assign->target.id);
                if (!slot)
                    return error(assign->target.span,
                                 "cannot write runtime region at compile time");
                if (*slot && !std::get<Region>(ctx[assign->target.id]).writable)
                    return error(assign->target.span, "cannot modify immutable region");
                auto value = eval(assign->source, local);
                if (!value)
                    return value.error();
                *slot = *value;
            } else {
                auto value = eval(std::get<DoStmt>(stmt).value, local);
                if (!value)
                    return value.error();
            }
        }
        if (scope.tail)
            return eval(*scope.tail, local);
        return Constant{};
    }

    Result<Constant> eval_expr(const ExprAs& as, Span span, Frame& frame) {
        if (auto branch = std::get_if<Conditional>(&as)) {
            auto condition = eval(branch->condition, frame);
            if (!condition)
                return condition.error();
            return eval(std::get<bool>(*condition) ? branch->consequent : branch->alternative,
                        frame);
        }
        if (auto comparison = std::get_if<Comparison>(&as)) {
            auto lhs = eval(comparison->lhs, frame);
            if (!lhs)
                return lhs.error();
            auto rhs = eval(comparison->rhs, frame);
            if (!rhs)
                return rhs.error();
            if (auto truth = std::get_if<bool>(&*lhs))
                return Constant{compare(comparison->relation, *truth, std::get<bool>(*rhs))};
            return Constant{compare(comparison->relation, std::get<std::int32_t>(*lhs),
                                    std::get<std::int32_t>(*rhs))};
        }
        if (auto read = std::get_if<Read>(&as)) {
            auto slot = frame.slot(read->region);
            if (!slot)
                return error(span, "expected a compile-time constant");
            if (!*slot)
                return error(span, "read of uninitialized region");
            return Constant{**slot};
        }
        if (auto expr = std::get_if<BinaryExpr>(&as)) {
            auto lhs = integer(expr->lhs, frame);
            if (!lhs)
                return lhs.error();
            auto rhs = integer(expr->rhs, frame);
            if (!rhs)
                return rhs.error();
            auto result = calculate(expr->op, *lhs, *rhs);
            if (auto message = std::get_if<const char*>(&result))
                return error(expr->location, *message);
            return Constant{std::get<std::int32_t>(result)};
        }
        if (auto call = std::get_if<FnCall>(&as)) {
            const auto& fn = std::get<Fn>(ctx[call->fn]);
            if (!fn.body)
                return error(span, "compile-time call requires a completed fn body");

            Frame invocation;
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                auto value = eval(call->arguments[i], frame);
                if (!value)
                    return value.error();
                invocation.slots.emplace(fn.parameters[i], *value);
            }
            if (call_depth >= max_call_depth)
                return error(span, "compile-time call depth limit exceeded");

            ++call_depth;
            auto result = eval(*fn.body, invocation);
            --call_depth;
            return result;
        }
        return error(span, "expected a compile-time expression");
    }

public:
    explicit Evaluator(const Compctx& store) : ctx(store) {}

    Result<Constant> eval(EntRef use, Frame& frame) {
        if (remaining_steps == 0)
            return error(use.span, "compile-time evaluation step limit exceeded");
        --remaining_steps;

        const auto& entity = ctx[use.id];
        if (auto literal = std::get_if<Literal>(&entity))
            return std::visit([](auto value) { return Constant{value}; }, literal->value);
        if (std::holds_alternative<Unit>(entity))
            return Constant{};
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
    if (auto n = std::get_if<std::int32_t>(&*value))
        return ctx.integer(*n);
    if (auto truth = std::get_if<bool>(&*value))
        return Compctx::boolean(*truth);
    return Compctx::unit;
}
} // namespace islang
