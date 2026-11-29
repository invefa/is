#include "project.hpp"

namespace islang {
namespace {
Diag invalid(Span span, std::string message) {
    return {DiagId::invalid_operation, span, std::move(message)};
}

class Projection {
    const Compctx& ctx;
    lir::Module    module;
    lir::Fn        routine;

    // Calls refer to fn indices. Discover callees while projecting each routine.
    std::map<CompentRef, std::size_t> fn_indices;
    std::vector<EntRef>               fns;

    struct Local {
        std::size_t slot;
        bool        initialized;
        bool        possibly_initialized;
    };

    using Locals = std::map<CompentRef, Local>;
    Locals locals;

    struct ExitTarget {
        std::size_t              mark;
        std::size_t              repeat{};
        std::vector<std::size_t> jumps;
        std::optional<Locals>    incoming;
        std::optional<Locals>    backedges;
    };

    std::map<ExitId, ExitTarget> exits;

    static void merge_locals(Locals& left, const Locals& right) {
        for (auto it = left.begin(); it != left.end();) {
            auto other = right.find(it->first);
            if (other == right.end()) {
                it = left.erase(it);
                continue;
            }
            it->second.initialized          &= other->second.initialized;
            it->second.possibly_initialized |= other->second.possibly_initialized;
            ++it;
        }
    }

    void begin_target(ExitId id, Span span) {
        auto mark = routine.slots++;
        routine.code.push_back({lir::MarkStack{mark}, span});
        exits.emplace(id, ExitTarget{mark});
    }

    void end_target(ExitId id, bool normal_exit) {
        auto target = exits.extract(id);
        for (auto jump : target.mapped().jumps)
            std::get<lir::Jump>(routine.code[jump].op).target = routine.code.size();
        if (auto& incoming = target.mapped().incoming) {
            if (normal_exit)
                merge_locals(locals, *incoming);
            else
                locals = std::move(*incoming);
        }
    }

    bool completes(EntRef value) const {
        return ctx.type_of_value(value.id) != Compctx::never_type;
    }

    Status project_exit(const Exit& exit, Span span) {
        auto target = exits.find(exit.target);
        if (target == exits.end())
            return invalid(span, "control transfer has no active target");
        if (auto status = value(exit.value); !status)
            return status;
        if (!completes(exit.value))
            return std::monostate{};

        auto keep = ctx.value_type(exit.value.id) != ValueType::unit;
        routine.code.push_back({lir::UnwindStack{target->second.mark, keep}, span});
        if (exit.kind == ExitKind::return_) {
            emit_return(ctx.value_type(exit.value.id), span);
        } else if (exit.kind == ExitKind::continue_) {
            auto& backedges = target->second.backedges;
            if (backedges)
                merge_locals(*backedges, locals);
            else
                backedges = locals;
            routine.code.push_back({lir::Jump{target->second.repeat}, span});
        } else {
            auto& incoming = target->second.incoming;
            if (incoming)
                merge_locals(*incoming, locals);
            else
                incoming = locals;
            target->second.jumps.push_back(routine.code.size());
            routine.code.push_back({lir::Jump{}, span});
        }
        return std::monostate{};
    }

    std::map<CompentRef, std::size_t> statics;

    std::size_t static_slot(CompentRef id) {
        auto [slot, inserted] = statics.try_emplace(id, module.static_initializers.size());
        if (inserted) {
            const auto& region  = std::get<Region>(ctx[id]);
            const auto& initial = std::get<Literal>(ctx[region.initial->id]);
            module.static_initializers.push_back(initial.value);
        }
        return slot->second;
    }

    Status write(EntRef target) {
        if (ctx.region_of(target.id)->is_static) {
            if (!ctx.writable(target.id))
                return invalid(target.span, "cannot modify immutable region");
            routine.code.push_back({lir::StStatic{static_slot(target.id)}, target.span});
            return std::monostate{};
        }

        auto it = locals.find(target.id);
        if (it == locals.end())
            return invalid(target.span, "assignment requires a local region");
        if (it->second.possibly_initialized && !ctx.writable(target.id))
            return invalid(target.span, "cannot modify immutable region");
        routine.code.push_back({lir::StV{it->second.slot}, target.span});
        it->second.initialized = it->second.possibly_initialized = true;
        return std::monostate{};
    }

    Status read(EntRef region) {
        if (ctx.region_of(region.id)->is_static) {
            routine.code.push_back({lir::LdStatic{static_slot(region.id)}, region.span});
            return std::monostate{};
        }
        auto local = locals.find(region.id);
        if (local == locals.end())
            return invalid(region.span, "region has no instance in this frame");
        if (!local->second.initialized)
            return invalid(region.span, "read of uninitialized region");
        routine.code.push_back({lir::LdV{local->second.slot}, region.span});
        return std::monostate{};
    }

    Status conditional(const Conditional& branch) {
        if (auto status = value(branch.condition); !status)
            return status;

        auto entry     = locals;
        auto otherwise = routine.code.size();
        routine.code.push_back({lir::JumpFalse{}, branch.condition.span});
        if (auto status = value(branch.consequent); !status)
            return status;
        auto                       consequent = std::move(locals);
        std::optional<std::size_t> join;
        if (completes(branch.consequent)) {
            join = routine.code.size();
            routine.code.push_back({lir::Jump{}, branch.consequent.span});
        }
        std::get<lir::JumpFalse>(routine.code[otherwise].op).target = routine.code.size();

        locals = entry;
        if (auto status = value(branch.alternative); !status)
            return status;

        // A branch that transfers control contributes no state to this join.
        bool then_reaches_join = completes(branch.consequent);
        bool else_reaches_join = completes(branch.alternative);
        if (then_reaches_join && else_reaches_join)
            merge_locals(locals, consequent);
        else if (then_reaches_join)
            locals = std::move(consequent);

        // Keep just the regions in scope before the conditional.
        for (auto it = locals.begin(); it != locals.end();) {
            if (!entry.contains(it->first))
                it = locals.erase(it);
            else
                ++it;
        }
        if (join)
            std::get<lir::Jump>(routine.code[*join].op).target = routine.code.size();
        return std::monostate{};
    }

    Status while_expr(const While& loop, Span span) {
        auto entry = locals;

        if (loop.target)
            begin_target(*loop.target, span);
        auto repeat = routine.code.size();
        if (loop.target)
            exits.at(*loop.target).repeat = repeat;

        std::optional<std::size_t> condition_exit;
        if (loop.condition) {
            if (auto status = value(*loop.condition); !status)
                return status;
            condition_exit = routine.code.size();
            routine.code.push_back({lir::JumpFalse{}, loop.condition->span});
        }
        auto after_condition = locals;

        if (auto status = statement(DoStmt{loop.body}); !status)
            return status;
        std::optional<Locals> backedges;
        if (loop.target)
            backedges = std::move(exits.at(*loop.target).backedges);
        if (completes(loop.body)) {
            routine.code.push_back({lir::Jump{repeat}, loop.body.span});
            if (backedges)
                merge_locals(*backedges, locals);
            else
                backedges = locals;
        }

        // Initializing an outer immutable region is safe on an exit edge.
        // A backedge that initialized it could reenter the same write.
        if (backedges) {
            for (const auto& [id, state] : entry) {
                auto backedge = backedges->find(id);
                if (!state.possibly_initialized && backedge != backedges->end() &&
                    backedge->second.possibly_initialized && !ctx.writable(id))
                    return invalid(span, "loop can initialize an immutable region more than once");
            }
        }

        if (condition_exit) {
            std::get<lir::JumpFalse>(routine.code[*condition_exit].op).target = routine.code.size();
            // The condition runs on both paths. The body can execute zero times.
            if (backedges) {
                for (auto& [id, local] : after_condition) {
                    if (auto state = backedges->find(id); state != backedges->end())
                        local.possibly_initialized |= state->second.possibly_initialized;
                }
            }
        }
        locals = std::move(after_condition);

        if (condition_exit) {
            if (auto status = value(loop.alternative); !status)
                return status;
        }
        if (loop.target)
            end_target(*loop.target, condition_exit && completes(loop.alternative));
        return std::monostate{};
    }

    Status call_fn(const FnCall& invocation, Span span) {
        for (auto argument : invocation.arguments) {
            if (auto status = value(argument); !status)
                return status;
        }

        auto index = fn_indices.find(invocation.fn);
        if (index == fn_indices.end()) {
            auto next = fns.size();
            index     = fn_indices.emplace(invocation.fn, next).first;
            fns.push_back({invocation.fn, span});
        }
        routine.code.push_back({lir::FnCall{index->second}, span});
        return std::monostate{};
    }

    using Pending = std::vector<std::variant<EntRef, lir::Lir>>;

    Status project_expr(const ExprAs& expr, Span span, Pending& pending) {
        if (auto branch = std::get_if<Conditional>(&expr))
            return conditional(*branch);
        if (auto call = std::get_if<FnCall>(&expr))
            return call_fn(*call, span);

        if (auto assertion = std::get_if<Assert>(&expr)) {
            pending.emplace_back(lir::Lir{lir::Assert{}, span});
            pending.emplace_back(assertion->condition);
            return std::monostate{};
        }
        if (auto loop = std::get_if<While>(&expr))
            return while_expr(*loop, span);
        if (auto exit = std::get_if<Exit>(&expr))
            return project_exit(*exit, span);

        if (auto comparison = std::get_if<Comparison>(&expr)) {
            pending.emplace_back(lir::Lir{
                lir::Compare{comparison->relation, ctx.value_type(comparison->lhs.id)}, span});
            pending.emplace_back(comparison->rhs);
            pending.emplace_back(comparison->lhs);
        } else if (auto binary = std::get_if<BinaryExpr>(&expr)) {
            pending.emplace_back(
                lir::Lir{lir::BinOp{binary->op, ctx.value_type(binary->lhs.id)}, binary->location});
            pending.emplace_back(binary->rhs);
            pending.emplace_back(binary->lhs);
        } else {
            const auto& read = std::get<Read>(expr);
            return this->read({read.region, span});
        }
        return std::monostate{};
    }

    Status value(EntRef use) {
        // Expand expression descriptions iteratively at each use.
        Pending pending{use};
        while (!pending.empty()) {
            auto next = pending.back();
            pending.pop_back();
            if (auto instruction = std::get_if<lir::Lir>(&next)) {
                routine.code.push_back(*instruction);
                continue;
            }
            auto        operand = std::get<EntRef>(next);
            const auto& compent = ctx[operand.id];
            if (auto literal = std::get_if<Literal>(&compent)) {
                routine.code.push_back({lir::Push{literal->value}, operand.span});
            } else if (auto init = std::get_if<ArrayInit>(&compent)) {
                auto element = std::get<Array>(ctx[init->type]).element;
                pending.emplace_back(lir::Lir{
                    lir::MakeArray{ctx.value_type_of(element), init->elements.size()}, operand.span});
                for (auto it = init->elements.rbegin(); it != init->elements.rend(); ++it)
                    pending.emplace_back(*it);
            } else if (auto index = std::get_if<ArrayIndex>(&compent)) {
                pending.emplace_back(lir::Lir{lir::ArrayGet{}, index->index.span});
                pending.emplace_back(index->index);
                pending.emplace_back(index->base);
            } else if (auto expr = std::get_if<Expr>(&compent)) {
                if (auto status = project_expr(expr->as, operand.span, pending); !status)
                    return status;
            } else if (auto scope = std::get_if<Scope>(&compent)) {
                if (auto status = body(scope->body, operand.span); !status)
                    return status;
            } else if (ctx.region_of(operand.id)) {
                if (auto status = read(operand); !status)
                    return status;
            } else if (!std::holds_alternative<Unit>(compent)) {
                return invalid(operand.span, "expected runtime value");
            }
        }
        return std::monostate{};
    }

    Status statement(const Declare& op) {
        const auto& region = *ctx.region_of(op.region.id);
        if (!is_stored_value(ctx.value_type_of(region.type)))
            return invalid(op.region.span, "runtime local type must be scalar or array");
        locals.insert_or_assign(op.region.id, Local{routine.slots++, false, false});
        if (!op.initial)
            return std::monostate{};
        return statement(Assign{op.region, *op.initial});
    }

    Status statement(const Assign& op) {
        if (auto status = value(op.source); !status)
            return status;
        if (std::holds_alternative<ArrayIndex>(ctx[op.target.id])) {
            if (!ctx.writable(op.target.id))
                return invalid(op.target.span, "cannot modify immutable region");

            auto root = op.target;
            std::vector<EntRef> indices;
            while (auto element = std::get_if<ArrayIndex>(&ctx[root.id])) {
                indices.push_back(element->index);
                root = element->base;
            }
            for (auto it = indices.rbegin(); it != indices.rend(); ++it)
                if (auto status = value(*it); !status)
                    return status;
            // An index expression can update the region. Read it after evaluating the indices.
            if (auto status = read(root); !status)
                return status;
            routine.code.push_back({lir::ArraySet{indices.size()}, op.target.span});
            return write(root);
        }
        return write(op.target);
    }

    Status statement(const DoStmt& op) {
        if (auto status = value(op.value); !status)
            return status;
        if (ctx.value_type(op.value.id) != ValueType::unit && completes(op.value))
            routine.code.push_back({lir::Drop{}, op.value.span});
        return std::monostate{};
    }

    Status body(const SemTree& scope, Span span) {
        if (scope.done_target)
            begin_target(*scope.done_target, span);
        for (const auto& op : scope.statements) {
            auto status = std::visit([this](const auto& step) { return statement(step); }, op);
            if (!status)
                return status;
        }
        bool natural = true;
        if (scope.tail) {
            if (auto status = value(*scope.tail); !status)
                return status;
            natural = completes(*scope.tail);
        } else if (!scope.statements.empty()) {
            if (auto stmt = std::get_if<DoStmt>(&scope.statements.back()))
                natural = completes(stmt->value);
        }
        if (scope.done_target)
            end_target(*scope.done_target, natural);
        return std::monostate{};
    }

    void emit_return(ValueType type, Span span) {
        routine.code.push_back({lir::Return{type}, span});
    }

    Status project_fn(EntRef ref) {
        const auto& fn = std::get<Fn>(ctx[ref.id]);
        if (!fn.body)
            return invalid(ref.span, "cannot project an incomplete fn");
        const auto& signature = std::get<FnType>(ctx[fn.signature]);

        // The first slots are initialized by the call, in declaration order.
        locals.clear();
        routine            = {};
        routine.parameters = fn.parameters.size();
        for (auto parameter : fn.parameters) {
            auto slot = routine.slots++;
            locals.emplace(parameter, Local{slot, true, true});
        }
        if (fn.return_target)
            begin_target(*fn.return_target, fn.body->span);
        if (auto status = value(*fn.body); !status)
            return status;
        if (fn.return_target)
            end_target(*fn.return_target, false);
        if (completes(*fn.body))
            emit_return(ctx.value_type_of(signature.result), fn.body->span);
        module.fns.push_back(std::move(routine));
        return std::monostate{};
    }

public:
    explicit Projection(const Compctx& ctx) : ctx(ctx) {}

    Result<lir::Module> run(const SemTree& entry, Span end) {
        if (auto status = body(entry, end); !status)
            return status.error();
        auto kind = ctx.value_type_of(entry.result);
        if (kind != ValueType::never)
            emit_return(kind, end);
        module.entry = std::move(routine);

        // Each fn may append additional callees, including targets in recursive cycles.
        for (std::size_t i = 0; i < fns.size(); ++i) {
            if (auto status = project_fn(fns[i]); !status)
                return status.error();
        }
        return std::move(module);
    }
};
} // namespace

Result<lir::Module> project(const SemTree& entry, const Compctx& ctx, Span end) {
    return Projection(ctx).run(entry, end);
}
} // namespace islang
