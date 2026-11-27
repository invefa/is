#include "project.hpp"
#include <cstdlib>
#include <limits>

namespace islang {
namespace {
Diagnostic invalid(SourceSpan span, std::string message) {
    return {DiagnosticCode::invalid_operation, span, std::move(message)};
}
Opcode opcode(BinaryOp op) {
    switch (op) {
    case BinaryOp::add: return Opcode::add;
    case BinaryOp::subtract: return Opcode::sub;
    case BinaryOp::multiply: return Opcode::mul;
    case BinaryOp::divide: return Opcode::div;
    }
    std::abort();
}
class Projection {
    const Entities& entities;
    Program program;
    struct Local { std::int32_t slot; bool initialized; };
    std::map<EntityId, Local> locals;

    Status write(ValueUse target) {
        auto it = locals.find(target.id);
        if (it == locals.end()) return invalid(target.span, "assignment requires a local region");
        if (it->second.initialized && !std::get<Region>(entities[target.id]).writable)
            return invalid(target.span, "cannot modify immutable region");
        program.code.push_back({Opcode::store, it->second.slot, target.span});
        it->second.initialized = true;
        return std::monostate{};
    }

    Status value(ValueUse use) {
        // Expand expression descriptions iteratively at each use.
        std::vector<std::variant<ValueUse, Instruction>> pending{use};
        while (!pending.empty()) {
            auto next = pending.back();
            pending.pop_back();
            if (auto instruction = std::get_if<Instruction>(&next)) {
                program.code.push_back(*instruction);
                continue;
            }
            auto operand = std::get<ValueUse>(next);
            const auto& entity = entities[operand.id];
            if (auto integer = std::get_if<std::int32_t>(&entity))
                program.code.push_back({Opcode::constant, *integer, operand.span});
            else if (auto binary = std::get_if<BinaryExpr>(&entity)) {
                pending.emplace_back(Instruction{opcode(binary->op), 0, binary->location});
                pending.emplace_back(binary->rhs);
                pending.emplace_back(binary->lhs);
            } else if (auto call = std::get_if<Call>(&entity)) {
                const auto& fn = std::get<Function>(entities[call->function]);
                // Evaluate all arguments in the caller before entering the callee.
                for (auto argument : call->arguments)
                    if (auto status = value(argument); !status) return status;
                auto caller = std::move(locals);
                locals.clear();
                for (auto it = fn.parameters.rbegin(); it != fn.parameters.rend(); ++it) {
                    if (program.slots > std::numeric_limits<std::int32_t>::max()) return invalid(operand.span, "too many slots");
                    auto slot = static_cast<std::int32_t>(program.slots++);
                    locals.emplace(*it, Local{slot, true});
                    program.code.push_back({Opcode::store, slot, operand.span});
                }
                if (auto status = value(fn.body); !status) return status;
                locals = std::move(caller);
            } else if (auto scope = std::get_if<Scope>(&entity)) {
                if (auto status = body(*scope); !status) return status;
            } else if (auto read = std::get_if<Read>(&entity)) {
                auto it = locals.find(read->region);
                if (it == locals.end()) return invalid(operand.span, "region has no instance in this frame");
                if (!it->second.initialized) return invalid(operand.span, "read of uninitialized region");
                program.code.push_back({Opcode::load, it->second.slot, operand.span});
            } else if (!std::holds_alternative<Unit>(entity))
                return invalid(operand.span, "expected runtime value");
        }
        return std::monostate{};
    }

    Status statement(const Declare& op) {
        const auto& region = std::get<Region>(entities[op.region.id]);
        if (region.type != Entities::i32_type) return invalid(op.region.span, "VM local type must be i32");
        if (program.slots > std::numeric_limits<std::int32_t>::max()) return invalid(op.region.span, "too many slots");
        locals.insert_or_assign(op.region.id, Local{static_cast<std::int32_t>(program.slots++), false});
        if (!region.initial) return std::monostate{};
        return statement(Assign{op.region, *region.initial});
    }
    Status statement(const Assign& op) {
        if (auto status = value(op.source); !status) return status;
        return write(op.target);
    }
    Status statement(const Evaluate& op) {
        if (auto status = value(op.value); !status) return status;
        if (entities.value_kind(op.value.id) == ValueKind::i32)
            program.code.push_back({Opcode::drop, 0, op.value.span});
        return std::monostate{};
    }
    Status body(const Scope& scope) {
        for (const auto& op : scope.statements) {
            auto status = std::visit([this](const auto& step) { return statement(step); }, op);
            if (!status) return status;
        }
        if (scope.tail) return value(*scope.tail);
        return std::monostate{};
    }

public:
    explicit Projection(const Entities& entities) : entities(entities) {}
    Result<Program> run(const Scope& entry, SourceSpan end) {
        if (auto status = body(entry); !status) return status.error();
        bool returns_i32 = entry.tail && entities.value_kind(entry.tail->id) == ValueKind::i32;
        program.code.push_back({returns_i32 ? Opcode::ret_i32 : Opcode::ret_unit, 0, end});
        return std::move(program);
    }
};
}
Result<Program> project(const Scope& entry, const Entities& entities, SourceSpan end) {
    return Projection(entities).run(entry, end);
}
}
