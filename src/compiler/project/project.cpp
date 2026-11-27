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

    // Calls refer to function indices. Discover callees while projecting each routine.
    std::map<CompentRef, std::size_t> function_indices;
    std::vector<EntRef>               functions;

    struct Local {
        std::size_t slot;
        bool        initialized;
        bool        possibly_initialized;
    };

    std::map<CompentRef, Local> locals;

    Status write(EntRef target) {
        auto it = locals.find(target.id);
        if (it == locals.end())
            return invalid(target.span, "assignment requires a local region");
        if (it->second.possibly_initialized && !std::get<Region>(ctx[target.id]).writable)
            return invalid(target.span, "cannot modify immutable region");
        routine.code.push_back({lir::StV{it->second.slot}, target.span});
        it->second.initialized = it->second.possibly_initialized = true;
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
        auto consequent = std::move(locals);
        auto join       = routine.code.size();
        routine.code.push_back({lir::Jump{}, branch.consequent.span});
        std::get<lir::JumpFalse>(routine.code[otherwise].op).target = routine.code.size();

        locals = entry;
        if (auto status = value(branch.alternative); !status)
            return status;

        // Only incoming regions survive the join. A read needs a write on both paths;
        // a write to an immutable region needs the region to be untouched on both.
        for (auto& [id, local] : entry) {
            const auto& then_local = consequent.at(id);
            const auto& else_local = locals.at(id);
            local.initialized      = then_local.initialized && else_local.initialized;
            local.possibly_initialized =
                then_local.possibly_initialized || else_local.possibly_initialized;
        }
        locals                                            = std::move(entry);
        std::get<lir::Jump>(routine.code[join].op).target = routine.code.size();
        return std::monostate{};
    }

    Status call_function(const FnCall& invocation, Span span) {
        for (auto argument : invocation.arguments) {
            if (auto status = value(argument); !status)
                return status;
        }

        auto index = function_indices.find(invocation.function);
        if (index == function_indices.end()) {
            auto next = functions.size();
            index     = function_indices.emplace(invocation.function, next).first;
            functions.push_back({invocation.function, span});
        }
        routine.code.push_back({lir::FnCall{index->second}, span});
        return std::monostate{};
    }

    Status value(EntRef use) {
        // Expand expression descriptions iteratively at each use.
        std::vector<std::variant<EntRef, lir::Lir>> pending{use};
        while (!pending.empty()) {
            auto next = pending.back();
            pending.pop_back();
            if (auto instruction = std::get_if<lir::Lir>(&next)) {
                routine.code.push_back(*instruction);
                continue;
            }
            auto        operand = std::get<EntRef>(next);
            const auto& entity  = ctx[operand.id];
            if (auto integer = std::get_if<std::int32_t>(&entity))
                routine.code.push_back({lir::Push{*integer}, operand.span});
            else if (auto truth = std::get_if<bool>(&entity))
                routine.code.push_back({lir::Push{*truth}, operand.span});
            else if (auto branch = std::get_if<Conditional>(&entity)) {
                if (auto status = conditional(*branch); !status)
                    return status;
            } else if (auto comparison = std::get_if<Comparison>(&entity)) {
                pending.emplace_back(lir::Lir{lir::Compare{comparison->relation}, operand.span});
                pending.emplace_back(comparison->rhs);
                pending.emplace_back(comparison->lhs);
            } else if (auto binary = std::get_if<BinaryExpr>(&entity)) {
                pending.emplace_back(lir::Lir{lir::BinOp{binary->op}, binary->location});
                pending.emplace_back(binary->rhs);
                pending.emplace_back(binary->lhs);
            } else if (auto call = std::get_if<FnCall>(&entity)) {
                if (auto status = call_function(*call, operand.span); !status)
                    return status;
            } else if (auto scope = std::get_if<Scope>(&entity)) {
                if (auto status = body(scope->body); !status)
                    return status;
            } else if (auto read = std::get_if<Read>(&entity)) {
                auto it = locals.find(read->region);
                if (it == locals.end())
                    return invalid(operand.span, "region has no instance in this frame");
                if (!it->second.initialized)
                    return invalid(operand.span, "read of uninitialized region");
                routine.code.push_back({lir::LdV{it->second.slot}, operand.span});
            } else if (!std::holds_alternative<Unit>(entity))
                return invalid(operand.span, "expected runtime value");
        }
        return std::monostate{};
    }

    Status statement(const Declare& op) {
        const auto& region = std::get<Region>(ctx[op.region.id]);
        if (region.type != Compctx::i32_type && region.type != Compctx::bool_type)
            return invalid(op.region.span, "runtime local type must be scalar");
        locals.insert_or_assign(op.region.id, Local{routine.slots++, false, false});
        if (!region.initial)
            return std::monostate{};
        return statement(Assign{op.region, *region.initial});
    }

    Status statement(const Assign& op) {
        if (auto status = value(op.source); !status)
            return status;
        return write(op.target);
    }

    Status statement(const DoStmt& op) {
        if (auto status = value(op.value); !status)
            return status;
        if (ctx.value_type(op.value.id) != ValueType::unit)
            routine.code.push_back({lir::Drop{}, op.value.span});
        return std::monostate{};
    }

    Status body(const SemTree& scope) {
        for (const auto& op : scope.statements) {
            auto status = std::visit([this](const auto& step) { return statement(step); }, op);
            if (!status)
                return status;
        }
        if (scope.tail)
            return value(*scope.tail);
        return std::monostate{};
    }

    void emit_return(ValueType type, Span span) {
        routine.code.push_back({lir::Return{type}, span});
    }

    Status project_function(EntRef function) {
        const auto& fn = std::get<Fn>(ctx[function.id]);
        if (!fn.body)
            return invalid(function.span, "cannot project an incomplete function");
        const auto& signature = std::get<FnType>(ctx[fn.signature]);

        // The first slots are initialized by the call, in declaration order.
        locals.clear();
        routine            = {};
        routine.parameters = fn.parameters.size();
        for (auto parameter : fn.parameters) {
            auto slot = routine.slots++;
            locals.emplace(parameter, Local{slot, true, true});
        }
        if (auto status = value(*fn.body); !status)
            return status;
        emit_return(Compctx::value_type_of(signature.result), fn.body->span);
        module.functions.push_back(std::move(routine));
        return std::monostate{};
    }

public:
    explicit Projection(const Compctx& ctx) : ctx(ctx) {}

    Result<lir::Module> run(const SemTree& entry, Span end) {
        if (auto status = body(entry); !status)
            return status.error();
        auto kind = entry.tail ? ctx.value_type(entry.tail->id) : ValueType::unit;
        emit_return(kind, end);
        module.entry = std::move(routine);

        // Each function may append additional callees, including targets in recursive cycles.
        for (std::size_t i = 0; i < functions.size(); ++i) {
            if (auto status = project_function(functions[i]); !status)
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
