#include "eval.hpp"
#include <algorithm>
#include <span>

namespace islang {
namespace {
struct ConstantArray;
using Constant = std::variant<std::monostate, std::int32_t, std::int64_t, bool, std::string,
                              std::shared_ptr<const ConstantArray>>;

struct ConstantArray {
    CompentRef           type;
    std::vector<Constant> elements;
};

std::optional<std::size_t> checked_index(const Constant& value, std::size_t size) {
    auto narrow = std::get_if<std::int32_t>(&value);
    auto wide = std::get_if<std::int64_t>(&value);
    if (!narrow && !wide)
        return {};
    auto index = narrow ? static_cast<std::int64_t>(*narrow) : *wide;
    if (index < 0 || static_cast<std::uint64_t>(index) >= size)
        return {};
    return static_cast<std::size_t>(index);
}

Result<Constant> replace_element(const Constant& value, std::span<const EntRef> indices,
                                 std::span<const Constant> offsets, const Constant& replacement) {
    if (indices.empty())
        return replacement;
    auto array = std::get_if<std::shared_ptr<const ConstantArray>>(&value);
    auto index = array ? checked_index(offsets.front(), (*array)->elements.size()) : std::nullopt;
    if (!index)
        return Diag{DiagId::invalid_operation, indices.front().span, "array index out of bounds"};
    auto item = replace_element((*array)->elements[*index], indices.subspan(1), offsets.subspan(1),
                                replacement);
    if (!item)
        return item.error();
    auto updated = **array;
    updated.elements[*index] = std::move(item).value();
    return Constant{std::make_shared<const ConstantArray>(std::move(updated))};
}

void observe(Evaluations& trace, CompentRef entity, const std::optional<EvalValue>& value) {
    auto [entry, first] = trace.try_emplace(entity, value);
    if (!first && entry->second != value)
        entry->second.reset();
}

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
    Evaluations*   trace;
    std::size_t    remaining_steps = 100'000;

    static Diag error(Span span, std::string message) {
        return {DiagId::invalid_operation, span, std::move(message)};
    }

    Result<Outcome> read(EntRef region, Frame& frame) {
        auto slot = frame.slot(region.id);
        if (!slot)
            return Diag{DiagId::runtime_dependency, region.span, "expected a compile-time constant"};
        if (!*slot)
            return error(region.span, "read of uninitialized region");
        return Outcome{**slot};
    }

    Result<Outcome> store(const Assign& assignment, Frame& frame) {
        auto root = assignment.target;
        std::vector<EntRef> indices;
        while (auto index = std::get_if<ArrayIndex>(&ctx[root.id])) {
            indices.push_back(index->index);
            root = index->base;
        }
        auto slot = frame.slot(root.id);
        if (!slot)
            return Diag{DiagId::runtime_dependency, assignment.target.span,
                        "cannot write runtime region at compile time"};
        if ((*slot || !indices.empty()) && !ctx.writable(root.id))
            return error(assignment.target.span, "cannot modify immutable region");
        auto source = eval(assignment.source, frame);
        if (!source || source->target)
            return source;
        if (indices.empty()) {
            *slot = source->value;
            return Outcome{};
        }
        std::reverse(indices.begin(), indices.end());
        std::vector<Constant> offsets;
        for (auto index : indices) {
            auto value = eval(index, frame);
            if (!value || value->target)
                return value;
            offsets.push_back(value->value);
        }
        if (!*slot)
            return error(root.span, "read of uninitialized region");
        auto updated = replace_element(**slot, indices, offsets, source->value);
        if (!updated)
            return updated.error();
        *slot = std::move(updated).value();
        return Outcome{};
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
                auto value = store(*assign, local);
                if (!value || value->target)
                    return value;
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
        if (std::holds_alternative<FnCall>(as) || std::holds_alternative<Assert>(as))
            return Diag{DiagId::runtime_dependency, span, "fn calls are only allowed at runtime"};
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
        if (auto access = std::get_if<Read>(&as))
            return read({access->region, span}, frame);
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
        return error(span, "expected a compile-time expression");
    }

public:
    Evaluator(const Compctx& store, Evaluations* trace) : ctx(store), trace(trace) {}

    Result<Outcome> eval(EntRef use, Frame& frame) {
        if (remaining_steps == 0)
            return error(use.span, "compile-time evaluation step limit exceeded");
        --remaining_steps;

        const auto& entity = ctx[use.id];
        if (auto literal = std::get_if<Literal>(&entity))
            return std::visit([](auto value) { return Outcome{Constant{value}}; }, literal->value);
        if (std::holds_alternative<Unit>(entity))
            return Outcome{};
        auto outcome = [&]() -> Result<Outcome> {
            if (auto init = std::get_if<ArrayInit>(&entity)) {
                ConstantArray array{init->type, {}};
                array.elements.reserve(init->elements.size());
                for (auto element : init->elements) {
                    auto item = eval(element, frame);
                    if (!item || item->target)
                        return item;
                    array.elements.push_back(item->value);
                }
                return Outcome{std::make_shared<const ConstantArray>(std::move(array))};
            }
            if (auto index = std::get_if<ArrayIndex>(&entity)) {
                auto base = eval(index->base, frame);
                if (!base || base->target)
                    return base;
                auto offset = eval(index->index, frame);
                if (!offset || offset->target)
                    return offset;
                const auto& array = std::get<std::shared_ptr<const ConstantArray>>(base->value);
                auto position = checked_index(offset->value, array->elements.size());
                if (!position)
                    return error(index->index.span, "array index out of bounds");
                return Outcome{array->elements[*position]};
            }
            if (auto scope = std::get_if<Scope>(&entity))
                return block(scope->body, frame);
            if (auto expr = std::get_if<Expr>(&entity))
                return eval_expr(expr->as, use.span, frame);
            if (ctx.region_of(use.id))
                return read(use, frame);
            return error(use.span, "expected a compile-time constant");
        }();
        if (trace && outcome && !outcome->target) {
            std::visit([&](const auto& value) {
                if constexpr (!std::is_same_v<std::decay_t<decltype(value)>,
                                              std::shared_ptr<const ConstantArray>>)
                    observe(*trace, use.id, EvalValue{value});
            }, outcome->value);
        }
        return outcome;
    }
};

CompentRef materialize(const Constant& value, Span span, Compctx& ctx) {
    return std::visit([&](const auto& item) -> CompentRef {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
            return Compctx::unit;
        } else if constexpr (std::is_same_v<T, bool>) {
            return Compctx::boolean(item);
        } else if constexpr (std::is_same_v<T, std::shared_ptr<const ConstantArray>>) {
            ArrayInit array{item->type, {}};
            array.elements.reserve(item->elements.size());
            for (const auto& element : item->elements)
                array.elements.push_back({materialize(element, span, ctx), span});
            return ctx.add(std::move(array));
        } else {
            return ctx.intern_literal(item);
        }
    }, value);
}
} // namespace

Result<CompentRef> evaluate(EntRef use, Compctx& ctx, Evaluations* trace) {
    Frame frame;
    Evaluations evaluations;
    auto value = Evaluator(ctx, trace ? &evaluations : nullptr).eval(use, frame);
    if (!value)
        return value.error();
    if (value->target)
        return Diag{DiagId::invalid_operation, use.span,
                    "control transfer escapes compile-time evaluation"};
    if (trace)
        for (const auto& [entity, result] : evaluations)
            observe(*trace, entity, result);
    return materialize(value->value, use.span, ctx);
}
} // namespace islang
