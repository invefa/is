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
        case BinaryOp::add:
            return Opcode::add;
        case BinaryOp::subtract:
            return Opcode::sub;
        case BinaryOp::multiply:
            return Opcode::mul;
        case BinaryOp::remainder:
            return Opcode::rem;
        case BinaryOp::divide:
            return Opcode::div;
    }
    std::abort();
}

class Projection {
    const Entities& entities;
    Program         program;

    struct Local {
        std::int32_t slot;
        bool         initialized;
        bool         possibly_initialized;
    };

    std::map<EntityId, Local> locals;

    Status write(ValueUse target) {
        auto it = locals.find(target.id);
        if (it == locals.end())
            return invalid(target.span, "assignment requires a local region");
        if (it->second.possibly_initialized && !std::get<Region>(entities[target.id]).writable)
            return invalid(target.span, "cannot modify immutable region");
        program.code.push_back({Opcode::store, it->second.slot, target.span});
        it->second.initialized = it->second.possibly_initialized = true;
        return std::monostate{};
    }

    Status patch_jump(std::size_t at) {
        if (program.code.size() > std::numeric_limits<std::int32_t>::max())
            return invalid(program.code[at].span, "jump target exceeds VM address range");
        program.code[at].operand = static_cast<std::int32_t>(program.code.size());
        return std::monostate{};
    }

    Status conditional(const Conditional& branch) {
        if (auto status = value(branch.condition); !status)
            return status;

        auto entry     = locals;
        auto otherwise = program.code.size();
        program.code.push_back({Opcode::jump_false, 0, branch.condition.span});
        if (auto status = value(branch.consequent); !status)
            return status;
        auto consequent = std::move(locals);
        auto join       = program.code.size();
        program.code.push_back({Opcode::jump, 0, branch.consequent.span});
        if (auto status = patch_jump(otherwise); !status)
            return status;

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
        locals = std::move(entry);
        return patch_jump(join);
    }

    Status call_function(const Call& invocation, SourceSpan span) {
        const auto& fn = std::get<Function>(entities[invocation.function]);

        // Evaluate all arguments in the caller before entering the callee.
        for (auto argument : invocation.arguments)
            if (auto status = value(argument); !status)
                return status;

        auto caller = std::move(locals);
        locals.clear();

        // The last argument is on top of the operand stack.
        for (auto it = fn.parameters.rbegin(); it != fn.parameters.rend(); ++it) {
            if (program.slots > std::numeric_limits<std::int32_t>::max())
                return invalid(span, "too many slots");
            auto slot = static_cast<std::int32_t>(program.slots++);
            locals.emplace(*it, Local{slot, true, true});
            program.code.push_back({Opcode::store, slot, span});
        }

        if (auto status = value(fn.body); !status)
            return status;
        locals = std::move(caller);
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
            auto        operand = std::get<ValueUse>(next);
            const auto& entity  = entities[operand.id];
            if (auto integer = std::get_if<std::int32_t>(&entity))
                program.code.push_back({Opcode::constant, *integer, operand.span});
            else if (auto truth = std::get_if<bool>(&entity))
                program.code.push_back({Opcode::constant, *truth, operand.span});
            else if (auto branch = std::get_if<Conditional>(&entity)) {
                if (auto status = conditional(*branch); !status)
                    return status;
            } else if (auto comparison = std::get_if<Comparison>(&entity)) {
                pending.emplace_back(Instruction{
                    Opcode::compare, static_cast<int>(comparison->relation), operand.span});
                pending.emplace_back(comparison->rhs);
                pending.emplace_back(comparison->lhs);
            } else if (auto binary = std::get_if<BinaryExpr>(&entity)) {
                pending.emplace_back(Instruction{opcode(binary->op), 0, binary->location});
                pending.emplace_back(binary->rhs);
                pending.emplace_back(binary->lhs);
            } else if (auto call = std::get_if<Call>(&entity)) {
                if (auto status = call_function(*call, operand.span); !status)
                    return status;
            } else if (auto scope = std::get_if<Scope>(&entity)) {
                if (auto status = body(*scope); !status)
                    return status;
            } else if (auto read = std::get_if<Read>(&entity)) {
                auto it = locals.find(read->region);
                if (it == locals.end())
                    return invalid(operand.span, "region has no instance in this frame");
                if (!it->second.initialized)
                    return invalid(operand.span, "read of uninitialized region");
                program.code.push_back({Opcode::load, it->second.slot, operand.span});
            } else if (!std::holds_alternative<Unit>(entity))
                return invalid(operand.span, "expected runtime value");
        }
        return std::monostate{};
    }

    Status statement(const Declare& op) {
        const auto& region = std::get<Region>(entities[op.region.id]);
        if (region.type != Entities::i32_type && region.type != Entities::bool_type)
            return invalid(op.region.span, "VM local type must be scalar");
        if (program.slots > std::numeric_limits<std::int32_t>::max())
            return invalid(op.region.span, "too many slots");
        locals.insert_or_assign(op.region.id,
                                Local{static_cast<std::int32_t>(program.slots++), false, false});
        if (!region.initial)
            return std::monostate{};
        return statement(Assign{op.region, *region.initial});
    }

    Status statement(const Assign& op) {
        if (auto status = value(op.source); !status)
            return status;
        return write(op.target);
    }

    Status statement(const Evaluate& op) {
        if (auto status = value(op.value); !status)
            return status;
        if (entities.value_kind(op.value.id) != ValueKind::unit)
            program.code.push_back({Opcode::drop, 0, op.value.span});
        return std::monostate{};
    }

    Status body(const Scope& scope) {
        for (const auto& op : scope.statements) {
            auto status = std::visit([this](const auto& step) { return statement(step); }, op);
            if (!status)
                return status;
        }
        if (scope.tail)
            return value(*scope.tail);
        return std::monostate{};
    }

public:
    explicit Projection(const Entities& entities) : entities(entities) {}

    Result<Program> run(const Scope& entry, SourceSpan end) {
        if (auto status = body(entry); !status)
            return status.error();
        auto   kind   = entry.tail ? entities.value_kind(entry.tail->id) : ValueKind::unit;
        Opcode result = Opcode::ret_unit;
        if (kind == ValueKind::i32)
            result = Opcode::ret_i32;
        if (kind == ValueKind::boolean)
            result = Opcode::ret_bool;
        program.code.push_back({result, 0, end});
        return std::move(program);
    }
};
} // namespace

Result<Program> project(const Scope& entry, const Entities& entities, SourceSpan end) {
    return Projection(entities).run(entry, end);
}
} // namespace islang
