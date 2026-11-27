#include "vm.hpp"
#include "base/arithmetic.hpp"
#include <ostream>

namespace islang {
namespace {
Diag trap(Span span, std::string message) {
    return {DiagId::vm_error, span, std::move(message)};
}

std::string_view mnemonic(Opcode op) {
    switch (op) {
        case Opcode::call:
            return "call";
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

void disassemble_routine(const VmFunction& routine, std::ostream& output) {
    output << "slots " << routine.slots << '\n';
    for (const auto& ins : routine.instream) {
        output << mnemonic(ins.opcode);
        if (ins.opcode == Opcode::constant || ins.opcode == Opcode::load ||
            ins.opcode == Opcode::store || ins.opcode == Opcode::jump ||
            ins.opcode == Opcode::jump_false || ins.opcode == Opcode::compare ||
            ins.opcode == Opcode::call)
            output << ' ' << ins.operand;
        output << '\n';
    }
}

struct Frame {
    const VmFunction&                        routine;
    std::size_t                              pc{};
    std::vector<std::optional<std::int32_t>> slots;
    std::vector<std::int32_t>                stack;

    explicit Frame(const VmFunction& routine) : routine(routine), slots(routine.slots) {}
};

constexpr std::size_t max_call_frames = 4096;
} // namespace

void disassemble(const Artifact& artifact, std::ostream& output) {
    disassemble_routine(artifact.entry, output);
    for (std::size_t i = 0; i < artifact.functions.size(); ++i) {
        const auto& function = artifact.functions[i];
        output << "function " << i << " params " << function.parameters << '\n';
        disassemble_routine(function, output);
    }
}

RunResult execute(const Artifact& artifact) {
    std::vector<Frame> frames;
    frames.emplace_back(artifact.entry);
    while (true) {
        auto&       frame = frames.back();
        const auto& code  = frame.routine.instream;
        if (frame.pc >= code.size())
            return trap({}, "missing return");

        auto&       slots = frame.slots;
        auto&       stack = frame.stack;
        const auto& ins   = code[frame.pc++];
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
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= code.size())
                    return trap(ins.span, "invalid jump target");
                if (ins.opcode == Opcode::jump_false) {
                    if (stack.empty())
                        return trap(ins.span, "missing branch condition");
                    bool condition = stack.back() != 0;
                    stack.pop_back();
                    if (condition)
                        break;
                }
                frame.pc = static_cast<std::size_t>(ins.operand);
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
            case Opcode::call: {
                if (ins.operand < 0 ||
                    static_cast<std::size_t>(ins.operand) >= artifact.functions.size())
                    return trap(ins.span, "invalid function index");
                const auto& callee = artifact.functions[ins.operand];
                if (callee.parameters > callee.slots || callee.parameters > stack.size())
                    return trap(ins.span, "invalid call arguments");
                if (frames.size() >= max_call_frames)
                    return trap(ins.span, "VM call depth limit exceeded");

                // The caller keeps its other operands, including those from enclosing expressions.
                Frame invocation(callee);
                auto  first = stack.size() - callee.parameters;
                for (std::size_t i = 0; i < callee.parameters; ++i)
                    invocation.slots[i] = stack[first + i];
                stack.resize(first);
                frames.push_back(std::move(invocation));
                break;
            }
            case Opcode::drop:
                if (stack.empty())
                    return trap(ins.span, "missing value for drop");
                stack.pop_back();
                break;
            case Opcode::ret_bool:
            case Opcode::ret_i32:
            case Opcode::ret_unit: {
                bool has_result = ins.opcode != Opcode::ret_unit;
                if (stack.size() != static_cast<std::size_t>(has_result))
                    return trap(ins.span, "invalid return stack");
                if (frames.size() == 1) {
                    if (!has_result)
                        return std::monostate{};
                    if (ins.opcode == Opcode::ret_bool)
                        return stack.back() != 0;
                    return stack.back();
                }

                auto result = has_result ? stack.back() : 0;
                frames.pop_back();
                if (has_result)
                    frames.back().stack.push_back(result);
                break;
            }
            default:
                return trap(ins.span, "unknown opcode");
        }
    }
}
} // namespace islang
