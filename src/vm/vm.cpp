#include "vm.hpp"
#include "base/arithmetic.hpp"
#include <bit>
#include <ostream>
#include <span>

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
        case Opcode::constant_bits:
            return "const.bits";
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
        case Opcode::make_array:
            return "array.make";
        case Opcode::array_get:
            return "array.get";
        case Opcode::array_set:
            return "array.set";
        case Opcode::ret_array:
            return "ret.array";
        case Opcode::ret_number:
            return "ret";
    }
    return "invalid";
}

void disassemble_routine(const VmFn& routine, std::ostream& output) {
    output << "slots " << routine.slots << '\n';
    for (const auto& ins : routine.instream) {
        output << mnemonic(ins.opcode);
        if (ins.opcode == Opcode::ret_number ||
            (ins.operand != 0 &&
             (ins.opcode == Opcode::add || ins.opcode == Opcode::sub || ins.opcode == Opcode::mul ||
              ins.opcode == Opcode::div || ins.opcode == Opcode::rem)))
            output << '.' << number_name(static_cast<ValueType>(ins.operand));
        if (ins.opcode == Opcode::make_array)
            output << ' ' << ArrayOperand::decode(ins.operand).count;
        else if (ins.opcode == Opcode::constant || ins.opcode == Opcode::constant_i64 ||
                 ins.opcode == Opcode::constant_str || ins.opcode == Opcode::constant_bits ||
                 ins.opcode == Opcode::load ||
            ins.opcode == Opcode::store || ins.opcode == Opcode::load_static ||
            ins.opcode == Opcode::store_static || ins.opcode == Opcode::jump ||
            ins.opcode == Opcode::jump_false || ins.opcode == Opcode::compare ||
            ins.opcode == Opcode::call || ins.opcode == Opcode::mark_stack ||
            ins.opcode == Opcode::unwind_stack || ins.opcode == Opcode::unwind_value ||
            ins.opcode == Opcode::array_set)
            output << ' ' << ins.operand;
        output << '\n';
    }
}

struct Frame {
    const VmFn&                              routine;
    std::size_t                              pc{};
    std::vector<std::optional<VmWord>>       slots;
    std::vector<VmWord>                     stack;

    explicit Frame(const VmFn& routine) : routine(routine), slots(routine.slots) {}
};

constexpr std::size_t max_call_frames = 4096;

const VmArray* array_of(const VmWord& word) {
    auto array = std::get_if<VmArrayRef>(&word);
    return array ? array->get() : nullptr;
}

std::optional<std::size_t> checked_index(const VmWord& word, std::size_t size) {
    auto index = std::get_if<std::int64_t>(&word);
    if (!index || *index < 0 || static_cast<std::uint64_t>(*index) >= size)
        return {};
    return static_cast<std::size_t>(*index);
}

std::optional<VmWord> replace_element(const VmWord& word, std::span<const VmWord> indices,
                                    const VmWord& value) {
    if (indices.empty())
        return value;
    auto array = array_of(word);
    if (!array)
        return {};
    auto index = checked_index(indices.front(), array->elements.size());
    if (!index)
        return {};
    auto replacement = replace_element(array->elements[*index], indices.subspan(1), value);
    if (!replacement || (array->element == ValueType::array) != (array_of(*replacement) != nullptr))
        return {};
    auto updated = *array;
    updated.elements[*index] = std::move(*replacement);
    return VmArrayRef{std::make_shared<const VmArray>(std::move(updated))};
}
} // namespace

void render_array(const VmArray& array, const Artifact& artifact, std::ostream& output) {
    output << '[';
    for (std::size_t i = 0; i < array.elements.size(); ++i) {
        if (i != 0)
            output << ", ";
        const auto& value = array.elements[i];
        if (auto nested = array_of(value)) {
            render_array(*nested, artifact, output);
        } else {
            auto scalar = std::get<std::int64_t>(value);
            if (array.element == ValueType::boolean) {
                output << (scalar ? "true" : "false");
            } else if (array.element == ValueType::str) {
                if (scalar < 0 || static_cast<std::uint64_t>(scalar) >= artifact.strings.size()) {
                    output << "<invalid string>";
                    continue;
                }
                output << '"';
                for (auto c : artifact.strings[scalar]) {
                    switch (c) {
                        case '\n': output << "\\n"; break;
                        case '\r': output << "\\r"; break;
                        case '\t': output << "\\t"; break;
                        case '\\': output << "\\\\"; break;
                        case '"':  output << "\\\""; break;
                        default:   output << c; break;
                    }
                }
                output << '"';
            } else {
                output << number_text({array.element, std::bit_cast<std::uint64_t>(scalar)});
            }
        }
    }
    output << ']';
}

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
            case Opcode::constant_bits:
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
                    slot = std::move(stack.back());
                    stack.pop_back();
                }
                break;
            }
            case Opcode::make_array: {
                auto [count, element] = ArrayOperand::decode(ins.operand);
                if (count > stack.size() || !is_stored_value(element))
                    return trap(ins.span, "invalid array construction");
                auto first = stack.end() - static_cast<std::ptrdiff_t>(count);
                for (auto it = first; it != stack.end(); ++it)
                    if ((element == ValueType::array) != (array_of(*it) != nullptr))
                        return trap(ins.span, "invalid array element");
                auto array = VmArray{element, {first, stack.end()}};
                stack.erase(first, stack.end());
                stack.emplace_back(std::make_shared<const VmArray>(std::move(array)));
                break;
            }
            case Opcode::array_get: {
                if (stack.size() < 2)
                    return trap(ins.span, "missing array operand");
                auto array = array_of(stack[stack.size() - 2]);
                if (!array)
                    return trap(ins.span, "expected array operand");
                auto index = checked_index(stack.back(), array->elements.size());
                if (!index)
                    return trap(ins.span, "array index out of bounds");
                auto item = array->elements[*index];
                stack.pop_back();
                stack.back() = std::move(item);
                break;
            }
            case Opcode::array_set: {
                if (ins.operand <= 0 || stack.size() < 2 ||
                    static_cast<std::uint64_t>(ins.operand) > stack.size() - 2)
                    return trap(ins.span, "invalid indexed assignment");
                auto first = stack.size() - 2 - static_cast<std::size_t>(ins.operand);
                auto path = std::span<const VmWord>(stack).subspan(
                    first + 1, static_cast<std::size_t>(ins.operand));
                auto updated = replace_element(stack.back(), path, stack[first]);
                if (!updated)
                    return trap(ins.span, "array index out of bounds or invalid element");
                stack.resize(first);
                stack.push_back(std::move(*updated));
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
                    auto value = stack.empty() ? nullptr : std::get_if<std::int64_t>(&stack.back());
                    if (!value)
                        return trap(ins.span, "missing scalar for static store");
                    slot = *value;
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
                auto left = std::get_if<std::int64_t>(&stack[stack.size() - 2]);
                auto right = std::get_if<std::int64_t>(&stack.back());
                if (!left || !right)
                    return trap(ins.span, "arithmetic requires scalar operands");
                auto lhs = *left;
                auto rhs = *right;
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
                auto type = static_cast<ValueType>(ins.operand);
                if (ins.operand < 0 || ins.operand > static_cast<std::int64_t>(ValueType::f64) ||
                    !is_number(type))
                    return trap(ins.span, "invalid arithmetic type");
                auto result = calculate(op, {type, std::bit_cast<std::uint64_t>(lhs)},
                                       {type, std::bit_cast<std::uint64_t>(rhs)});
                if (auto message = std::get_if<std::string>(&result))
                    return trap(ins.span, *message);
                stack.back() = std::bit_cast<std::int64_t>(std::get<Number>(result).bits);
                break;
            }
            case Opcode::jump:
            case Opcode::jump_false:
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= code.size())
                    return trap(ins.span, "invalid jump target");
                if (ins.opcode == Opcode::jump_false) {
                    auto value = stack.empty() ? nullptr : std::get_if<std::int64_t>(&stack.back());
                    if (!value)
                        return trap(ins.span, "missing branch condition");
                    bool condition = *value != 0;
                    stack.pop_back();
                    if (condition)
                        break;
                }
                frame.pc = static_cast<std::size_t>(ins.operand);
                break;
            case Opcode::compare: {
                auto relation = ins.operand & 0xff;
                auto kind = ins.operand >> 8;
                if (stack.size() < 2 || kind < 0 ||
                    kind > static_cast<std::int64_t>(ValueType::f64) ||
                    relation > static_cast<int>(Relation::greater_equal))
                    return trap(ins.span, "invalid comparison");
                auto lhs = std::get_if<std::int64_t>(&stack[stack.size() - 2]);
                auto rhs = std::get_if<std::int64_t>(&stack.back());
                if (!lhs || !rhs)
                    return trap(ins.span, "comparison requires scalar operands");
                auto type = static_cast<ValueType>(kind);
                if (!is_scalar(type))
                    return trap(ins.span, "invalid comparison type");
                auto op = static_cast<Relation>(relation);
                auto result = is_number(type)
                    ? compare(op, {type, std::bit_cast<std::uint64_t>(*lhs)},
                                  {type, std::bit_cast<std::uint64_t>(*rhs)})
                    : compare(op, *lhs, *rhs);
                stack.pop_back();
                stack.back() = static_cast<std::int64_t>(result);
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
                auto size = mark ? std::get_if<std::int64_t>(&*mark) : nullptr;
                if (!size || *size < 0 || static_cast<std::uint64_t>(*size) > stack.size() ||
                    (keep && static_cast<std::uint64_t>(*size) == stack.size()))
                    return trap(ins.span, "invalid stack unwind");
                auto value = keep ? stack.back() : VmWord{};
                stack.resize(static_cast<std::size_t>(*size));
                if (keep)
                    stack.push_back(value);
                break;
            }
            case Opcode::assert_:
                if (stack.empty() || !std::holds_alternative<std::int64_t>(stack.back()))
                    return trap(ins.span, "missing assert condition");
                if (!std::get<std::int64_t>(stack.back()))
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
            case Opcode::ret_array:
            case Opcode::ret_number:
            case Opcode::ret_unit: {
                bool has_result = ins.opcode != Opcode::ret_unit;
                if (stack.size() != static_cast<std::size_t>(has_result))
                    return trap(ins.span, "invalid return stack");
                if (has_result && (ins.opcode == Opcode::ret_array) !=
                    (array_of(stack.back()) != nullptr))
                    return trap(ins.span, "invalid return value");
                auto type = static_cast<ValueType>(ins.operand);
                if (ins.opcode == Opcode::ret_number &&
                    (ins.operand < 0 || ins.operand > static_cast<std::int64_t>(ValueType::f64) ||
                     !is_number(type)))
                    return trap(ins.span, "invalid return type");
                if (frames.size() == 1) {
                    if (!has_result)
                        return std::monostate{};
                    if (ins.opcode == Opcode::ret_array)
                        return std::get<VmArrayRef>(stack.back());
                    auto scalar = std::get<std::int64_t>(stack.back());
                    if (ins.opcode == Opcode::ret_number)
                        return Number{type, std::bit_cast<std::uint64_t>(scalar)};
                    if (ins.opcode == Opcode::ret_bool)
                        return scalar != 0;
                    if (ins.opcode == Opcode::ret_i64)
                        return scalar;
                    if (ins.opcode == Opcode::ret_str) {
                        auto index = scalar;
                        if (index < 0 || static_cast<std::size_t>(index) >= artifact.strings.size())
                            return trap(ins.span, "invalid string return value");
                        return artifact.strings[index];
                    }
                    return static_cast<std::int32_t>(scalar);
                }

                auto result = has_result ? stack.back() : VmWord{};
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
