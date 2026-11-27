#include "vm.hpp"
#include "base/arithmetic.hpp"
#include <ostream>

namespace islang {
namespace {
Diagnostic trap(SourceSpan span, std::string message) {
    return {DiagnosticCode::vm_error, span, std::move(message)};
}

std::string_view mnemonic(Opcode op) {
    switch (op) {
        case Opcode::constant:
            return "const.i32";
        case Opcode::load:
            return "load";
        case Opcode::store:
            return "store";
        case Opcode::add:
            return "add";
        case Opcode::sub:
            return "sub";
        case Opcode::mul:
            return "mul";
        case Opcode::rem:
            return "rem";
        case Opcode::div:
            return "div";
        case Opcode::jump:
            return "jump";
        case Opcode::jump_false:
            return "jump.false";
        case Opcode::compare:
            return "compare";
        case Opcode::ret_bool:
            return "ret.bool";
        case Opcode::drop:
            return "drop";
        case Opcode::ret_i32:
            return "ret.i32";
        case Opcode::ret_unit:
            return "ret.unit";
    }
    return "invalid";
}
} // namespace

void disassemble(const Program& program, std::ostream& output) {
    output << "slots " << program.slots << '\n';
    for (const auto& ins : program.code) {
        output << mnemonic(ins.opcode);
        if (ins.opcode == Opcode::constant || ins.opcode == Opcode::load ||
            ins.opcode == Opcode::store || ins.opcode == Opcode::jump ||
            ins.opcode == Opcode::jump_false || ins.opcode == Opcode::compare)
            output << ' ' << ins.operand;
        output << '\n';
    }
}

RunResult execute(const Program& program) {
    std::vector<std::optional<std::int32_t>> slots(program.slots);
    std::vector<std::int32_t>                stack;
    for (std::size_t pc = 0; pc < program.code.size();) {
        const auto& ins = program.code[pc++];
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
                    if (!slot)
                        return trap(ins.span, "read of uninitialized region");
                    stack.push_back(*slot);
                } else {
                    if (stack.empty())
                        return trap(ins.span, "missing value for store");
                    slot = stack.back();
                    stack.pop_back();
                }
                break;
            }
            case Opcode::add:
            case Opcode::sub:
            case Opcode::mul:
            case Opcode::rem:
            case Opcode::div: {
                if (stack.size() < 2)
                    return trap(ins.span, "missing arithmetic operand");
                auto rhs = stack.back();
                stack.pop_back();
                BinaryOp op = BinaryOp::divide;
                if (ins.opcode == Opcode::add)
                    op = BinaryOp::add;
                else if (ins.opcode == Opcode::sub)
                    op = BinaryOp::subtract;
                else if (ins.opcode == Opcode::mul)
                    op = BinaryOp::multiply;
                else if (ins.opcode == Opcode::rem)
                    op = BinaryOp::remainder;
                auto result = calculate(op, stack.back(), rhs);
                if (auto message = std::get_if<const char*>(&result))
                    return trap(ins.span, *message);
                stack.back() = std::get<std::int32_t>(result);
                break;
            }
            case Opcode::jump:
            case Opcode::jump_false:
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= program.code.size())
                    return trap(ins.span, "invalid jump target");
                if (ins.opcode == Opcode::jump_false) {
                    if (stack.empty())
                        return trap(ins.span, "missing branch condition");
                    bool condition = stack.back() != 0;
                    stack.pop_back();
                    if (condition)
                        break;
                }
                pc = static_cast<std::size_t>(ins.operand);
                break;
            case Opcode::compare: {
                if (stack.size() < 2 || ins.operand < 0 ||
                    ins.operand > static_cast<int>(Relation::greater_equal))
                    return trap(ins.span, "invalid comparison");
                auto rhs = stack.back();
                stack.pop_back();
                stack.back() = compare(static_cast<Relation>(ins.operand), stack.back(), rhs);
                break;
            }
            case Opcode::ret_bool:
                if (stack.size() != 1)
                    return trap(ins.span, "invalid bool return stack");
                return stack.back() != 0;
            case Opcode::drop:
                if (stack.empty())
                    return trap(ins.span, "missing value for drop");
                stack.pop_back();
                break;
            case Opcode::ret_i32:
                if (stack.size() != 1)
                    return trap(ins.span, "invalid i32 return stack");
                return stack.back();
            case Opcode::ret_unit:
                if (!stack.empty())
                    return trap(ins.span, "invalid unit return stack");
                return std::monostate{};
            default:
                return trap(ins.span, "unknown opcode");
        }
    }
    return trap({}, "missing return");
}
} // namespace islang
