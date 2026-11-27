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
}

std::optional<Diagnostic> Projector::value(ValueUse use, const std::vector<Entity>& entities) {
    // Expand expression descriptions at each use. A region always reads this frame.
    std::vector<std::variant<ValueUse, Instruction>> pending{use};
    while (!pending.empty()) {
        auto next = pending.back();
        pending.pop_back();
        if (auto* instruction = std::get_if<Instruction>(&next)) {
            program.code.push_back(*instruction);
            continue;
        }
        auto operand = std::get<ValueUse>(next);
        const auto& entity = entities[operand.id];
        switch (entity.kind) {
        case Kind::integer:
            program.code.push_back({Opcode::constant, entity.value, operand.span});
            break;
        case Kind::region: {
            auto local = locals.find(operand.id);
            if (local == locals.end()) return invalid(operand.span, "region has no instance in this frame");
            if (!local->second.initialized) return invalid(operand.span, "read of uninitialized region");
            program.code.push_back({Opcode::load, local->second.slot, operand.span});
            break;
        }
        case Kind::binary: {
            const auto& expr = *entity.binary;
            pending.emplace_back(Instruction{opcode(expr.op), 0, expr.location});
            pending.emplace_back(expr.rhs);
            pending.emplace_back(expr.lhs);
            break;
        }
        default: return invalid(operand.span, "expected i32 value");
        }
    }
    return {};
}

std::optional<Diagnostic> Projector::declare_region(Id id, const std::vector<Entity>& entities, SourceSpan span) {
    const auto& region = entities[id];
    if (region.type != 0) return invalid(span, "VM local type must be i32");
    if (program.slots > std::numeric_limits<std::int32_t>::max()) return invalid(span, "too many local slots");
    auto slot = static_cast<std::int32_t>(program.slots++);
    locals.emplace(id, Local{slot, false});
    if (region.initial) {
        if (auto error = value({*region.initial, span}, entities)) return error;
        return write(id, entities, span);
    }
    return {};
}

std::optional<Diagnostic> Projector::write(Id id, const std::vector<Entity>& entities, SourceSpan span) {
    auto local = locals.find(id);
    if (local == locals.end()) return invalid(span, "assignment requires a local region");
    if (local->second.initialized && !entities[id].writable)
        return invalid(span, "cannot modify immutable region");
    program.code.push_back({Opcode::store, local->second.slot, span});
    local->second.initialized = true;
    return {};
}

void Projector::discard(SourceSpan span) { program.code.push_back({Opcode::drop, 0, span}); }
Program Projector::finish(bool has_value, SourceSpan span) {
    program.code.push_back({has_value ? Opcode::ret_i32 : Opcode::ret_unit, 0, span});
    return std::move(program);
}
}
