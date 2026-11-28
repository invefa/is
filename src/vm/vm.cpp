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
        case Opcode::constant_i64:
            return "const.i64";
        case Opcode::constant_str:
            return "const.str";
        case Opcode::load:
            return "load";
        case Opcode::store:
            return "store";
        case Opcode::load_static:
            return "load.static";
        case Opcode::store_static:
            return "store.static";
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
        case Opcode::mark_stack:
            return "mark.stack";
        case Opcode::unwind_stack:
            return "unwind.stack";
        case Opcode::unwind_value:
            return "unwind.value";
        case Opcode::assert_:
            return "assert";
        case Opcode::drop:
            return "drop";
        case Opcode::ret_i32:
            return "ret.i32";
        case Opcode::ret_i64:
            return "ret.i64";
        case Opcode::ret_str:
            return "ret.str";
        case Opcode::ret_unit:
            return "ret.unit";
    }
    return "invalid";
}

void disassemble_routine(const VmFn& routine, std::ostream& output) {
    output << "slots " << routine.slots << '\n';
    for (const auto& ins : routine.instream) {
        output << mnemonic(ins.opcode);
        if (ins.operand == 1 &&
            (ins.opcode == Opcode::add || ins.opcode == Opcode::sub || ins.opcode == Opcode::mul ||
             ins.opcode == Opcode::div || ins.opcode == Opcode::rem))
            output << ".i64";
        if (ins.opcode == Opcode::constant || ins.opcode == Opcode::constant_i64 ||
            ins.opcode == Opcode::constant_str || ins.opcode == Opcode::load ||
            ins.opcode == Opcode::store || ins.opcode == Opcode::load_static ||
            ins.opcode == Opcode::store_static || ins.opcode == Opcode::jump ||
            ins.opcode == Opcode::jump_false || ins.opcode == Opcode::compare ||
            ins.opcode == Opcode::call || ins.opcode == Opcode::mark_stack ||
            ins.opcode == Opcode::unwind_stack || ins.opcode == Opcode::unwind_value)
            output << ' ' << ins.operand;
        output << '\n';
    }
}

struct Frame {
    const VmFn&                              routine;
    std::size_t                              pc{};
    std::vector<std::optional<std::int64_t>> slots;
    std::vector<std::int64_t>                stack;

    explicit Frame(const VmFn& routine) : routine(routine), slots(routine.slots) {}
};

constexpr std::size_t max_call_frames = 4096;
} // namespace

void disassemble(const Artifact& artifact, std::ostream& output) {
    for (std::size_t i = 0; i < artifact.static_initializers.size(); ++i)
        output << "static " << i << " = " << artifact.static_initializers[i] << '\n';
    disassemble_routine(artifact.entry, output);
    for (std::size_t i = 0; i < artifact.fns.size(); ++i) {
        const auto& fn = artifact.fns[i];
        output << "fn " << i << " params " << fn.parameters << '\n';
        disassemble_routine(fn, output);
    }
}

RunResult execute(const Artifact& artifact) {
    // Static regions are shared by the frames of one execution.
    auto               statics = artifact.static_initializers;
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
            case Opcode::constant_str:
                if (ins.operand < 0 ||
                    static_cast<std::size_t>(ins.operand) >= artifact.strings.size())
                    return trap(ins.span, "invalid string constant");
                [[fallthrough]];
            case Opcode::constant:
            case Opcode::constant_i64:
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
            case Opcode::load_static:
            case Opcode::store_static: {
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= statics.size())
                    return trap(ins.span, "invalid static slot");
                auto& slot = statics[ins.operand];
                if (ins.opcode == Opcode::load_static) {
                    stack.push_back(slot);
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
                auto arithmetic = [&](auto left, auto right) -> std::optional<Diag> {
                    auto result = calculate(op, left, right);
                    if (auto message = std::get_if<const char*>(&result))
                        return trap(ins.span, *message);
                    stack.back() = std::get<decltype(left)>(result);
                    return {};
                };
                auto error = ins.operand == 1 ? arithmetic(stack.back(), rhs)
                                              : arithmetic(static_cast<std::int32_t>(stack.back()),
                                                           static_cast<std::int32_t>(rhs));
                if (error)
                    return *error;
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
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= artifact.fns.size())
                    return trap(ins.span, "invalid fn index");
                const auto& callee = artifact.fns[ins.operand];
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
            case Opcode::mark_stack:
            case Opcode::unwind_stack:
            case Opcode::unwind_value: {
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= slots.size())
                    return trap(ins.span, "invalid stack mark");
                auto& mark = slots[ins.operand];
                if (ins.opcode == Opcode::mark_stack) {
                    mark = static_cast<std::int64_t>(stack.size());
                    break;
                }
                bool keep = ins.opcode == Opcode::unwind_value;
                if (!mark || *mark < 0 || static_cast<std::uint64_t>(*mark) > stack.size() ||
                    (keep && static_cast<std::uint64_t>(*mark) == stack.size()))
                    return trap(ins.span, "invalid stack unwind");
                auto value = keep ? stack.back() : 0;
                stack.resize(static_cast<std::size_t>(*mark));
                if (keep)
                    stack.push_back(value);
                break;
            }
            case Opcode::assert_:
                if (stack.empty())
                    return trap(ins.span, "missing assert condition");
                if (!stack.back())
                    return trap(ins.span, "assertion failed");
                stack.pop_back();
                break;
            case Opcode::drop:
                if (stack.empty())
                    return trap(ins.span, "missing value for drop");
                stack.pop_back();
                break;
            case Opcode::ret_bool:
            case Opcode::ret_i32:
            case Opcode::ret_i64:
            case Opcode::ret_str:
            case Opcode::ret_unit: {
                bool has_result = ins.opcode != Opcode::ret_unit;
                if (stack.size() != static_cast<std::size_t>(has_result))
                    return trap(ins.span, "invalid return stack");
                if (frames.size() == 1) {
                    if (!has_result)
                        return std::monostate{};
                    if (ins.opcode == Opcode::ret_bool)
                        return stack.back() != 0;
                    if (ins.opcode == Opcode::ret_i64)
                        return stack.back();
                    if (ins.opcode == Opcode::ret_str) {
                        auto index = stack.back();
                        if (index < 0 || static_cast<std::size_t>(index) >= artifact.strings.size())
                            return trap(ins.span, "invalid string return value");
                        return artifact.strings[index];
                    }
                    return static_cast<std::int32_t>(stack.back());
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
