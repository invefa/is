#include "vm.hpp"
#include "storage.hpp"
#include "base/arithmetic.hpp"
#include <bit>
#include <iomanip>
#include <ostream>
#include <span>

namespace islang {
namespace {
Diag trap(Span span, std::string message) {
    return {DiagId::vm_error, span, std::move(message)};
}

std::variant<std::int64_t, Diag> read_union_member(const VmWord* word, ValueType type, Span span) {
    auto storage = word ? std::get_if<VmUnion>(word) : nullptr;
    auto bytes = representation_bytes(type);
    if (!storage || bytes == 0)
        return trap(span, "invalid union read");
    if (storage->initialized < bytes)
        return trap(span, "read of uninitialized union bytes");
    auto scalar = storage->read(type);
    if (!scalar)
        return trap(span, "invalid union member representation");
    return std::bit_cast<std::int64_t>(*scalar);
}

std::string_view mnemonic(Opcode op) {
    switch (op) {
        case Opcode::call:
            return "call";
        case Opcode::call_indirect:
            return "call.indirect";
        case Opcode::constant_fn:
            return "const.fn";
        case Opcode::make_closure:
            return "closure.make";
        case Opcode::ret_fn:
            return "ret.fn";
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
        case Opcode::bit_op:
            return "bits";
        case Opcode::initialized:
            return "initialized";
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
        case Opcode::span_stride:
            return "span.stride";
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
        case Opcode::make_slice:
            return "slice.make";
        case Opcode::length:
            return "array.len";
        case Opcode::address:
            return "address";
        case Opcode::offset_address:
            return "address.offset";
        case Opcode::read_only_address:
            return "address.readonly";
        case Opcode::read_pointer:
            return "pointer.read";
        case Opcode::write_pointer:
            return "pointer.write";
        case Opcode::close_local:
            return "close.local";
        case Opcode::make_union:
            return "union.make";
        case Opcode::read_union:
            return "union.read";
        case Opcode::write_union:
            return "union.write";
        case Opcode::address_union_member:
            return "union.address";
        case Opcode::uninitialized:
            return "uninitialized";
        case Opcode::ret_union:
            return "ret.union";
        case Opcode::ret_pointer:
            return "ret.pointer";
        case Opcode::make_product:
            return "product.make";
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
            ins.opcode == Opcode::call || ins.opcode == Opcode::call_indirect ||
            ins.opcode == Opcode::constant_fn || ins.opcode == Opcode::make_closure ||
            ins.opcode == Opcode::mark_stack ||
            ins.opcode == Opcode::unwind_stack || ins.opcode == Opcode::unwind_value ||
            ins.opcode == Opcode::initialized || ins.opcode == Opcode::bit_op ||
            ins.opcode == Opcode::array_set || ins.opcode == Opcode::make_product ||
            ins.opcode == Opcode::make_slice || ins.opcode == Opcode::close_local ||
            ins.opcode == Opcode::address || ins.opcode == Opcode::offset_address ||
            ins.opcode == Opcode::make_union || ins.opcode == Opcode::read_union ||
            ins.opcode == Opcode::write_union || ins.opcode == Opcode::address_union_member)
            output << ' ' << ins.operand;
        output << '\n';
    }
}

struct Frame {
    const VmFn&                              routine;
    std::size_t                              pc{};
    std::vector<std::shared_ptr<VmCell>>     slots;
    std::vector<VmWord>                     stack;

    explicit Frame(const VmFn& routine) : routine(routine), slots(routine.slots) {}
};

constexpr std::size_t max_call_frames = 4096;

} // namespace

void render_union(VmUnion value, std::ostream& output) {
    auto flags = output.flags();
    output << "union(0x" << std::hex << value.bits << std::dec;
    output.flags(flags);
    output << ", " << value.initialized << " initialized bytes)";
}

void render_array(const VmArray& array, const Artifact& artifact, std::ostream& output) {
    output << (array.parts ? '(' : '[');
    for (std::size_t i = 0; i < array.size(); ++i) {
        if (i != 0)
            output << ", ";
        const auto& value = array.at(i);
        if (auto nested = array_of(value)) {
            render_array(*nested, artifact, output);
        } else if (auto storage = std::get_if<VmUnion>(&value)) {
            render_union(*storage, output);
        } else if (auto fn = std::get_if<VmFnRef>(&value)) {
            output << "<fn " << fn->index << '>';
        } else if (auto address = std::get_if<VmPointerRef>(&value)) {
            output << ((*address)->cell.expired() ? "<expired pointer>" : "<pointer>");
        } else if (std::holds_alternative<std::monostate>(value)) {
            output << "<uninitialized>";
        } else {
            auto scalar = std::get<std::int64_t>(value);
            auto type = array.type_at(i);
            if (type == ValueType::unit) {
                output << "()";
            } else if (type == ValueType::boolean) {
                output << (scalar ? "true" : "false");
            } else if (type == ValueType::str) {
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
                output << number_text({type, std::bit_cast<std::uint64_t>(scalar)});
            }
        }
    }
    if (array.parts && array.elements.size() == 1)
        output << ',';
    output << (array.parts ? ')' : ']');
}

void disassemble(const Artifact& artifact, std::ostream& output) {
    for (const auto& item : artifact.native_exports)
        output << "export " << abi_name(item.abi) << ' ' << std::quoted(item.symbol)
               << " = fn " << item.fn << '\n';
    for (std::size_t i = 0; i < artifact.static_initializers.size(); ++i)
        output << "static " << i << " = " << artifact.static_initializers[i] << '\n';
    for (std::size_t i = 0; i < artifact.closures.size(); ++i) {
        const auto& layout = artifact.closures[i];
        output << "closure " << i << " fn " << layout.fn << " slots";
        for (auto slot : layout.slots)
            output << ' ' << slot;
        output << '\n';
    }
    disassemble_routine(artifact.entry, output);
    for (std::size_t i = 0; i < artifact.fns.size(); ++i) {
        const auto& fn = artifact.fns[i];
        output << "fn " << i << " params " << fn.parameters;
        if (fn.captures)
            output << " captures " << fn.captures;
        output << '\n';
        disassemble_routine(fn, output);
    }
}

RunResult execute(const Artifact& artifact) {
    // Static regions are shared by the frames of one execution.
    std::vector<std::shared_ptr<VmCell>> statics(artifact.static_initializers.size());
    for (std::size_t i = 0; i < statics.size(); ++i)
        store(statics[i], artifact.static_initializers[i]);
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
            case Opcode::constant_fn:
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= artifact.fns.size())
                    return trap(ins.span, "invalid fn index");
                stack.push_back(VmFnRef{static_cast<std::size_t>(ins.operand)});
                break;
            case Opcode::make_closure: {
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= artifact.closures.size())
                    return trap(ins.span, "invalid closure layout index");
                const auto& layout = artifact.closures[ins.operand];
                if (layout.fn >= artifact.fns.size() ||
                    artifact.fns[layout.fn].captures != layout.slots.size())
                    return trap(ins.span, "invalid closure layout");

                auto environment = std::make_shared<VmEnvironment>();
                environment->cells.reserve(layout.slots.size());
                for (auto slot : layout.slots) {
                    if (slot >= slots.size() || !slots[slot])
                        return trap(ins.span, "capture of uninitialized region");
                    environment->cells.push_back(slots[slot]);
                }
                stack.emplace_back(VmFnRef{layout.fn, std::move(environment)});
                break;
            }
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
            case Opcode::uninitialized:
                stack.emplace_back(std::monostate{});
                break;
            case Opcode::initialized: {
                auto operand = AddressOperand::decode(ins.operand);
                if (ins.operand < 0 || operand.slot >= slots.size() || operand.depth > stack.size())
                    return trap(ins.span, "invalid initialization check");
                auto path = std::span<const VmWord>(stack).last(operand.depth);
                const auto& slot = slots[operand.slot];
                auto part = slot ? selected(slot->value, path) : nullptr;
                const bool ready = part && initialized(*part);
                stack.resize(stack.size() - operand.depth);
                stack.emplace_back(static_cast<std::int64_t>(ready));
                break;
            }
            case Opcode::load:
            case Opcode::store:
            case Opcode::close_local: {
                if (ins.operand < 0 || static_cast<std::size_t>(ins.operand) >= slots.size())
                    return trap(ins.span, "invalid local slot");
                auto& slot = slots[ins.operand];
                if (ins.opcode == Opcode::close_local) {
                    slot.reset();
                } else if (ins.opcode == Opcode::load) {
                    if (!slot || std::holds_alternative<std::monostate>(slot->value))
                        return trap(ins.span, "read of uninitialized region");
                    stack.push_back(slot->value);
                } else {
                    if (stack.empty())
                        return trap(ins.span, "missing value for store");
                    store(slot, std::move(stack.back()));
                    stack.pop_back();
                }
                break;
            }
            case Opcode::make_union: {
                auto type = ArrayOperand::decode(ins.operand).element;
                if (type == ValueType::unavailable) {
                    stack.emplace_back(VmUnion{});
                } else {
                    auto initialized = stack.empty() ? std::nullopt :
                        update_union(VmUnion{}, {}, stack.back(), type);
                    if (!initialized)
                        return trap(ins.span, "invalid union initializer");
                    stack.back() = std::move(*initialized);
                }
                break;
            }
            case Opcode::read_union: {
                auto type = ArrayOperand::decode(ins.operand).element;
                auto result = read_union_member(stack.empty() ? nullptr : &stack.back(), type, ins.span);
                if (auto error = std::get_if<Diag>(&result))
                    return *error;
                stack.back() = std::get<std::int64_t>(result);
                break;
            }
            case Opcode::write_union: {
                auto [depth, type] = ArrayOperand::decode(ins.operand);
                if (stack.size() < 2 || depth > stack.size() - 2)
                    return trap(ins.span, "missing union write operand");
                auto first = stack.size() - 2 - static_cast<std::size_t>(depth);
                auto path = std::span<const VmWord>(stack).subspan(first + 1, depth);
                auto updated = update_union(stack.back(), path, stack[first], type);
                if (!updated)
                    return trap(ins.span, "invalid union write");
                stack.resize(first);
                stack.push_back(std::move(*updated));
                break;
            }
            case Opcode::make_slice: {
                if (ins.operand < 0 || ins.operand > 3)
                    return trap(ins.span, "invalid slice operand");
                bool lower = (ins.operand & 1) != 0;
                bool upper = (ins.operand & 2) != 0;
                auto count = static_cast<std::size_t>(1 + lower + upper);
                if (stack.size() < count)
                    return trap(ins.span, "missing slice operand");
                auto first = stack.size() - count;
                auto base = std::get_if<VmArrayRef>(&stack[first]);
                auto slice = base ? slice_of(*base, lower ? &stack[first + 1] : nullptr,
                                             upper ? &stack.back() : nullptr) : std::nullopt;
                if (!slice)
                    return trap(ins.span, "slice bounds out of range");
                stack.resize(first);
                stack.push_back(std::move(*slice));
                break;
            }
            case Opcode::length: {
                auto array = stack.empty() ? nullptr : array_of(stack.back());
                if (!array || array->parts)
                    return trap(ins.span, "length requires an array or slice");
                stack.back() = static_cast<std::int64_t>(array->size());
                break;
            }
            case Opcode::address:
            case Opcode::offset_address: {
                if (ins.operand < 0)
                    return trap(ins.span, "invalid address operand");
                bool offset = ins.opcode == Opcode::offset_address;
                auto operand = AddressOperand::decode(ins.operand);
                auto depth = offset ? static_cast<std::size_t>(ins.operand) : operand.depth;
                if (stack.size() < static_cast<std::size_t>(offset) ||
                    depth > stack.size() - static_cast<std::size_t>(offset))
                    return trap(ins.span, "missing address operand");
                auto first = stack.size() - depth - static_cast<std::size_t>(offset);
                VmPointer address;
                if (offset) {
                    auto parent = std::get_if<VmPointerRef>(&stack[first]);
                    if (!parent || !*parent)
                        return trap(ins.span, "expected pointer operand");
                    address = **parent;
                } else {
                    auto& storage = operand.is_static ? statics : slots;
                    if (operand.slot >= storage.size())
                        return trap(ins.span, "invalid address slot");
                    auto& slot = storage[operand.slot];
                    if (!slot)
                        store(slot, std::monostate{});
                    address = VmPointer{slot, {}, operand.writable};
                }
                auto indices = stack.begin() + first + static_cast<std::size_t>(offset);
                address.path.insert(address.path.end(), indices, indices + depth);
                auto cell = address.cell.lock();
                if (!cell)
                    return trap(ins.span, "address refers to a region outside its lifetime");
                if (address.union_member || !can_address(cell->value, address.path))
                    return trap(ins.span, "address index out of bounds");
                stack.resize(first);
                stack.emplace_back(std::make_shared<const VmPointer>(std::move(address)));
                break;
            }
            case Opcode::address_union_member: {
                auto pointer = stack.empty() ? nullptr : std::get_if<VmPointerRef>(&stack.back());
                auto type = ArrayOperand::decode(ins.operand).element;
                if (!pointer || !*pointer || (*pointer)->union_member || representation_bytes(type) == 0)
                    return trap(ins.span, "invalid union member address");
                auto address = **pointer;
                address.union_member = type;
                stack.back() = std::make_shared<const VmPointer>(std::move(address));
                break;
            }
            case Opcode::read_only_address: {
                auto pointer = stack.empty() ? nullptr : std::get_if<VmPointerRef>(&stack.back());
                if (!pointer || !*pointer)
                    return trap(ins.span, "expected pointer operand");
                if ((*pointer)->writable) {
                    auto address = **pointer;
                    address.writable = false;
                    stack.back() = std::make_shared<const VmPointer>(std::move(address));
                }
                break;
            }
            case Opcode::read_pointer:
            case Opcode::write_pointer: {
                bool write = ins.opcode != Opcode::read_pointer;
                if (stack.size() < static_cast<std::size_t>(1 + write))
                    return trap(ins.span, "missing pointer operand");
                auto handle = std::get_if<VmPointerRef>(&stack.back());
                if (!handle || !*handle)
                    return trap(ins.span, "expected pointer operand");
                auto pointer = *handle;
                auto cell = pointer->cell.lock();
                if (!cell)
                    return trap(ins.span, "pointer refers to a region outside its lifetime");
                auto member = pointer->union_member;
                const auto selected_value = selected(cell->value, pointer->path);
                if (!selected_value)
                    return trap(ins.span, "invalid pointer location");
                if (!initialized(*selected_value))
                    return trap(ins.span, write ? "write through pointer requires an initialized place" :
                                                  "read of uninitialized region through pointer");
                if (write) {
                    if (!pointer->writable)
                        return trap(ins.span, "cannot modify immutable region through pointer");
                    const auto& value = stack[stack.size() - 2];
                    auto updated = member
                        ? update_union(cell->value, pointer->path, value, *member)
                        : replace_element(cell->value, pointer->path, value);
                    if (!updated)
                        return trap(ins.span, "invalid pointer write");
                    cell->value = std::move(*updated);
                    stack.resize(stack.size() - 2);
                } else if (member) {
                    auto result = read_union_member(selected_value, *member, ins.span);
                    if (auto error = std::get_if<Diag>(&result))
                        return *error;
                    stack.back() = std::get<std::int64_t>(result);
                } else {
                    stack.back() = *selected_value;
                }
                break;
            }
            case Opcode::make_product: {
                if (ins.operand < 0 || static_cast<std::uint64_t>(ins.operand) >= artifact.products.size())
                    return trap(ins.span, "invalid product layout");
                const auto& parts = artifact.products[ins.operand];
                if (parts.size() > stack.size())
                    return trap(ins.span, "missing product component");
                auto first = stack.end() - static_cast<std::ptrdiff_t>(parts.size());
                for (std::size_t i = 0; i < parts.size(); ++i)
                    if (!std::holds_alternative<std::monostate>(first[i]) &&
                        !word_matches(first[i], parts[i]))
                        return trap(ins.span, "invalid product component");
                auto product = VmArray{ValueType::unavailable, {first, stack.end()}, parts};
                stack.erase(first, stack.end());
                stack.emplace_back(std::make_shared<const VmArray>(std::move(product)));
                break;
            }
            case Opcode::make_array: {
                auto [count, element] = ArrayOperand::decode(ins.operand);
                if (count > stack.size() || !is_stored_value(element))
                    return trap(ins.span, "invalid array construction");
                auto first = stack.end() - static_cast<std::ptrdiff_t>(count);
                for (auto it = first; it != stack.end(); ++it)
                    if (!word_matches(*it, element))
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
                auto index = checked_index(stack.back(), array->size());
                if (!index)
                    return trap(ins.span, "array index out of bounds");
                auto item = array->at(*index);
                if (std::holds_alternative<std::monostate>(item))
                    return trap(ins.span, "read of uninitialized region");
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
                    stack.push_back(slot->value);
                } else {
                    auto value = stack.empty() ? nullptr : std::get_if<std::int64_t>(&stack.back());
                    if (!value)
                        return trap(ins.span, "missing scalar for static store");
                    store(slot, *value);
                    stack.pop_back();
                }
                break;
            }
            case Opcode::bit_op:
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
                auto kind = ins.operand;
                if (ins.opcode == Opcode::bit_op) {
                    auto operation = ins.operand & 0xff;
                    if (operation < static_cast<int>(BinaryOp::bit_and) ||
                        operation > static_cast<int>(BinaryOp::shift_right))
                        return trap(ins.span, "invalid bit operation");
                    op = static_cast<BinaryOp>(operation);
                    kind >>= 8;
                }
                auto type = static_cast<ValueType>(kind);
                if (kind < 0 || kind > static_cast<std::int64_t>(ValueType::f64) ||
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
            case Opcode::span_stride: {
                const auto type = static_cast<ValueType>(ins.operand);
                if (stack.size() < 3 || ins.operand < 0 ||
                    ins.operand > static_cast<std::int64_t>(ValueType::character) ||
                    (!is_integer(type) && type != ValueType::character))
                    return trap(ins.span, "invalid span stride");
                const auto* high = std::get_if<std::int64_t>(&stack[stack.size() - 3]);
                const auto* low = std::get_if<std::int64_t>(&stack[stack.size() - 2]);
                const auto* stride = std::get_if<std::int64_t>(&stack.back());
                if (!high || !low || !stride || *stride == 0)
                    return trap(ins.span, "invalid span stride operands");
                const bool aligned = on_stride({type, std::bit_cast<std::uint64_t>(*high)},
                                               {type, std::bit_cast<std::uint64_t>(*low)},
                                               std::bit_cast<std::uint64_t>(*stride));
                stack.resize(stack.size() - 2);
                stack.back() = static_cast<std::int64_t>(aligned);
                break;
            }
            case Opcode::compare: {
                auto relation = ins.operand & 0xff;
                auto kind = ins.operand >> 8;
                if (stack.size() < 2 || kind < 0 ||
                    kind > static_cast<std::int64_t>(ValueType::character) ||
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
            case Opcode::call:
            case Opcode::call_indirect: {
                if (ins.operand < 0)
                    return trap(ins.span, "invalid call operand");
                const bool indirect = ins.opcode == Opcode::call_indirect;
                auto index = static_cast<std::size_t>(ins.operand);
                const VmEnvironment* environment = nullptr;
                if (indirect) {
                    const auto count = index;
                    if (count >= stack.size())
                        return trap(ins.span, "missing indirect call operands");
                    const auto* fn = std::get_if<VmFnRef>(&stack[stack.size() - count - 1]);
                    if (!fn || fn->index >= artifact.fns.size())
                        return trap(ins.span, "invalid indirect fn reference");
                    index = fn->index;
                    environment = fn->environment.get();
                    if (artifact.fns[index].parameters != count)
                        return trap(ins.span, "indirect call arity mismatch");
                }
                if (index >= artifact.fns.size())
                    return trap(ins.span, "invalid fn index");
                const auto& callee = artifact.fns[index];
                if (callee.parameters > callee.slots || callee.parameters > stack.size())
                    return trap(ins.span, "invalid call arguments");
                if (callee.captures > callee.slots - callee.parameters ||
                    callee.captures != (environment ? environment->cells.size() : 0))
                    return trap(ins.span, "invalid fn environment");
                if (frames.size() >= max_call_frames)
                    return trap(ins.span, "VM call depth limit exceeded");

                // An indirect call consumes the fn reference below its arguments.
                Frame invocation(callee);
                const auto first = stack.size() - callee.parameters;
                for (std::size_t i = 0; i < callee.parameters; ++i)
                    store(invocation.slots[i], stack[first + i]);
                if (environment) {
                    for (std::size_t i = 0; i < callee.captures; ++i)
                        invocation.slots[callee.parameters + i] = environment->cells[i];
                }
                stack.resize(first - static_cast<std::size_t>(indirect));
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
                    store(mark, static_cast<std::int64_t>(stack.size()));
                    break;
                }
                bool keep = ins.opcode == Opcode::unwind_value;
                auto size = mark ? std::get_if<std::int64_t>(&mark->value) : nullptr;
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
            case Opcode::ret_pointer:
            case Opcode::ret_union:
            case Opcode::ret_fn:
            case Opcode::ret_number:
            case Opcode::ret_unit: {
                bool has_result = ins.opcode != Opcode::ret_unit;
                if (stack.size() != static_cast<std::size_t>(has_result))
                    return trap(ins.span, "invalid return stack");
                if (has_result) {
                    bool valid = ins.opcode == Opcode::ret_array ? array_of(stack.back()) != nullptr :
                                 ins.opcode == Opcode::ret_pointer ? std::holds_alternative<VmPointerRef>(stack.back()) :
                                 ins.opcode == Opcode::ret_union ? std::holds_alternative<VmUnion>(stack.back()) :
                                 ins.opcode == Opcode::ret_fn ? std::holds_alternative<VmFnRef>(stack.back()) :
                                 std::holds_alternative<std::int64_t>(stack.back());
                    if (!valid)
                        return trap(ins.span, "invalid return value");
                }
                auto type = static_cast<ValueType>(ins.operand);
                if (ins.opcode == Opcode::ret_number &&
                    (ins.operand < 0 || ins.operand > static_cast<std::int64_t>(ValueType::character) ||
                     (!is_number(type) && type != ValueType::character)))
                    return trap(ins.span, "invalid return type");
                if (frames.size() == 1) {
                    if (!has_result)
                        return std::monostate{};
                    if (ins.opcode == Opcode::ret_array)
                        return std::get<VmArrayRef>(stack.back());
                    if (ins.opcode == Opcode::ret_pointer)
                        return std::get<VmPointerRef>(stack.back());
                    if (ins.opcode == Opcode::ret_union)
                        return std::get<VmUnion>(stack.back());
                    if (ins.opcode == Opcode::ret_fn)
                        return std::get<VmFnRef>(stack.back());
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
