#include "vm.hpp"
#include <limits>
#include <ostream>

namespace islang {
namespace {
Diagnostic trap(SourceSpan span, std::string message) {
    return {DiagnosticCode::vm_error, span, std::move(message)};
}

std::string_view mnemonic(Opcode op) {
    switch (op) {
    case Opcode::constant: return "const.i32";
    case Opcode::load: return "load";
    case Opcode::store: return "store";
    case Opcode::add: return "add";
    case Opcode::sub: return "sub";
    case Opcode::mul: return "mul";
    case Opcode::div: return "div";
    case Opcode::drop: return "drop";
    case Opcode::ret_i32: return "ret.i32";
    case Opcode::ret_unit: return "ret.unit";
    }
    return "invalid";
}
}

void disassemble(const Program& program, std::ostream& output) {
    output << "slots " << program.slots << '\n';
    for (const auto& ins : program.code) {
        output << mnemonic(ins.opcode);
        if (ins.opcode == Opcode::constant || ins.opcode == Opcode::load || ins.opcode == Opcode::store)
            output << ' ' << ins.operand;
        output << '\n';
    }
}

RunResult execute(const Program& program) {
    std::vector<std::optional<std::int32_t>> slots(program.slots);
    std::vector<std::int32_t> stack;
    for (const auto& ins : program.code) {
        switch (ins.opcode) {
        case Opcode::constant:
            stack.push_back(ins.operand);
            break;
        case Opcode::load:
        case Opcode::store: {
            if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= slots.size())
                return trap(ins.span, "invalid local slot");
            auto& slot = slots[ins.operand];
            if (ins.opcode == Opcode::load) {
                if (!slot) return trap(ins.span, "read of uninitialized region");
                stack.push_back(*slot);
            } else {
                if (stack.empty()) return trap(ins.span, "missing value for store");
                slot = stack.back();
                stack.pop_back();
            }
            break;
        }
        case Opcode::add:
        case Opcode::sub:
        case Opcode::mul:
        case Opcode::div: {
            if (stack.size() < 2) return trap(ins.span, "missing arithmetic operand");
            std::int64_t rhs = stack.back();
            stack.pop_back();
            std::int64_t lhs = stack.back();
            std::int64_t value;
            if (ins.opcode == Opcode::add) value = lhs + rhs;
            else if (ins.opcode == Opcode::sub) value = lhs - rhs;
            else if (ins.opcode == Opcode::mul) value = lhs * rhs;
            else {
                if (rhs == 0) return trap(ins.span, "division by zero");
                value = lhs / rhs;
            }
            if (value < std::numeric_limits<std::int32_t>::min() || value > std::numeric_limits<std::int32_t>::max())
                return trap(ins.span, "i32 overflow");
            stack.back() = static_cast<std::int32_t>(value);
            break;
        }
        case Opcode::drop:
            if (stack.empty()) return trap(ins.span, "missing value for drop");
            stack.pop_back();
            break;
        case Opcode::ret_i32:
            if (stack.size() != 1) return trap(ins.span, "invalid i32 return stack");
            return stack.back();
        case Opcode::ret_unit:
            if (!stack.empty()) return trap(ins.span, "invalid unit return stack");
            return std::monostate{};
        default:
            return trap(ins.span, "unknown opcode");
        }
    }
    return trap({}, "missing return");
}
}
