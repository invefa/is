#include "eval.hpp"

namespace islang {
namespace {
using Constant = std::variant<std::monostate, std::int32_t>;
struct Frame {
    std::map<EntityId, std::optional<std::int32_t>> slots;
    Frame* parent{};
    std::optional<std::int32_t>* slot(EntityId id) {
        for (auto frame = this; frame; frame = frame->parent) {
            auto it = frame->slots.find(id);
            if (it != frame->slots.end()) return &it->second;
        }
        return nullptr;
    }
};

class Evaluator {
    const Entities& entities;
    static Diagnostic error(SourceSpan span, std::string message) {
        return {DiagnosticCode::invalid_operation, span, std::move(message)};
    }
    Result<std::int32_t> integer(ValueUse use, Frame& frame) {
        auto value = eval(use, frame);
        if (!value) return value.error();
        if (auto n = std::get_if<std::int32_t>(&*value)) return *n;
        return error(use.span, "expected i32 constant");
    }
    Result<Constant> block(const Scope& scope, Frame& outer) {
        Frame local{{}, &outer};
        for (const auto& stmt : scope.statements) {
            if (auto decl = std::get_if<Declare>(&stmt)) {
                const auto& region = std::get<Region>(entities[decl->region.id]);
                auto& slot = local.slots[decl->region.id];
                if (region.initial) {
                    auto value = integer(*region.initial, local);
                    if (!value) return value.error();
                    slot = *value;
                }
            } else if (auto assign = std::get_if<Assign>(&stmt)) {
                auto slot = local.slot(assign->target.id);
                if (!slot) return error(assign->target.span, "cannot write runtime region at compile time");
                if (*slot && !std::get<Region>(entities[assign->target.id]).writable)
                    return error(assign->target.span, "cannot modify immutable region");
                auto value = integer(assign->source, local);
                if (!value) return value.error();
                *slot = *value;
            } else {
                auto value = eval(std::get<Evaluate>(stmt).value, local);
                if (!value) return value.error();
            }
        }
        if (scope.tail) return eval(*scope.tail, local);
        return Constant{};
    }
public:
    explicit Evaluator(const Entities& store) : entities(store) {}
    Result<Constant> eval(ValueUse use, Frame& frame) {
        const auto& entity = entities[use.id];
        if (auto n = std::get_if<std::int32_t>(&entity)) return Constant{*n};
        if (std::holds_alternative<Unit>(entity)) return Constant{};
        if (auto read = std::get_if<Read>(&entity)) {
            auto slot = frame.slot(read->region);
            if (!slot) return error(use.span, "expected a compile-time constant");
            if (!*slot) return error(use.span, "read of uninitialized region");
            return Constant{**slot};
        }
        if (auto expr = std::get_if<BinaryExpr>(&entity)) {
            auto lhs = integer(expr->lhs, frame);
            if (!lhs) return lhs.error();
            auto rhs = integer(expr->rhs, frame);
            if (!rhs) return rhs.error();
            auto result = calculate(expr->op, *lhs, *rhs);
            if (auto message = std::get_if<const char*>(&result)) return error(expr->location, *message);
            return Constant{std::get<std::int32_t>(result)};
        }
        if (auto scope = std::get_if<Scope>(&entity)) return block(*scope, frame);
        if (auto call = std::get_if<Call>(&entity)) {
            const auto& fn = std::get<Function>(entities[call->function]);
            Frame invocation;
            for (std::size_t i = 0; i < call->arguments.size(); ++i) {
                auto value = integer(call->arguments[i], frame);
                if (!value) return value.error();
                invocation.slots.emplace(fn.parameters[i], *value);
            }
            return eval(fn.body, invocation);
        }
        return error(use.span, "expected a compile-time constant");
    }
};
}
Result<EntityId> evaluate(ValueUse use, Entities& entities) {
    Frame frame;
    auto value = Evaluator(entities).eval(use, frame);
    if (!value) return value.error();
    if (auto n = std::get_if<std::int32_t>(&*value)) return entities.integer(*n);
    return Entities::unit;
}
}
