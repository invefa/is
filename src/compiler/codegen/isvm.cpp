#include "codegen.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <type_traits>

namespace islang {
namespace {
Result<Instruction> encode_index(Opcode opcode, std::size_t index, std::size_t count, Span span) {
    if (index >= count || index > std::numeric_limits<std::int32_t>::max())
        return Diag{DiagId::invalid_operation, span, "instruction operand exceeds ISVM range"};
    return Instruction{opcode, static_cast<std::int32_t>(index), span};
}

std::int64_t encode_scalar(const Scalar& scalar, std::vector<std::string>& strings) {
    return std::visit(
        [&](const auto& value) -> std::int64_t {
            if constexpr (std::is_same_v<std::decay_t<decltype(value)>, Number>) {
                return std::bit_cast<std::int64_t>(value.bits);
            } else if constexpr (std::is_integral_v<std::decay_t<decltype(value)>>) {
                return static_cast<std::int64_t>(value);
            } else {
                auto existing = std::find(strings.begin(), strings.end(), value);
                if (existing != strings.end())
                    return existing - strings.begin();
                auto index = strings.size();
                strings.push_back(value);
                return static_cast<std::int64_t>(index);
            }
        },
        scalar);
}

class Codegen {
    const lir::Fn& fn;
    std::size_t    fn_count;
    std::size_t    static_count;

    Artifact& artifact;

    Result<Instruction> encode(const lir::Push& op, Span span) const {
        auto opcode = Opcode::constant;
        if (auto number = std::get_if<Number>(&op.value); number && number->type != ValueType::i32)
            opcode = number->type == ValueType::i64 ? Opcode::constant_i64 : Opcode::constant_bits;
        if (std::holds_alternative<std::string>(op.value))
            opcode = Opcode::constant_str;
        return Instruction{opcode, encode_scalar(op.value, artifact.strings), span};
    }

    Result<Instruction> encode(const lir::LdV& op, Span span) const {
        return encode_index(Opcode::load, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::StV& op, Span span) const {
        return encode_index(Opcode::store, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::LdStatic& op, Span span) const {
        return encode_index(Opcode::load_static, op.slot, static_count, span);
    }

    Result<Instruction> encode(const lir::StStatic& op, Span span) const {
        return encode_index(Opcode::store_static, op.slot, static_count, span);
    }

    Result<Instruction> encode(const lir::BinOp& op, Span span) const {
        if (!is_number(op.type))
            return Diag{DiagId::invalid_operation, span,
                        "binary operation requires a numeric type"};
        auto type = static_cast<std::int64_t>(op.type);
        if (bitwise(op.op))
            return Instruction{Opcode::bit_op, (type << 8) | static_cast<int>(op.op), span};
        switch (op.op) {
            case BinaryOp::add:
                return Instruction{Opcode::add, type, span};
            case BinaryOp::subtract:
                return Instruction{Opcode::sub, type, span};
            case BinaryOp::multiply:
                return Instruction{Opcode::mul, type, span};
            case BinaryOp::divide:
                return Instruction{Opcode::div, type, span};
            case BinaryOp::remainder:
                return Instruction{Opcode::rem, type, span};
            default:
                break;
        }
        return Diag{DiagId::invalid_operation, span, "unsupported binary operation"};
    }

    Result<Instruction> encode(const lir::SpanStride& op, Span span) const {
        return Instruction{Opcode::span_stride, static_cast<std::int64_t>(op.type), span};
    }

    Result<Instruction> encode(const lir::Compare& op, Span span) const {
        auto type = static_cast<std::int64_t>(op.type);
        return Instruction{Opcode::compare, (type << 8) | static_cast<std::int64_t>(op.op), span};
    }

    Result<Instruction> encode(const lir::Assert&, Span span) const {
        return Instruction{Opcode::assert_, 0, span};
    }

    Result<Instruction> encode(const lir::Drop&, Span span) const {
        return Instruction{Opcode::drop, 0, span};
    }

    Result<Instruction> encode(const lir::MakeArray& op, Span span) const {
        if (op.count > std::numeric_limits<std::int32_t>::max() || !is_stored_value(op.element))
            return Diag{DiagId::invalid_operation, span, "array layout exceeds ISVM range"};
        return Instruction{Opcode::make_array, ArrayOperand{op.count, op.element}.encode(), span};
    }

    Result<Instruction> encode(const lir::MakeProduct& op, Span span) const {
        auto& products = artifact.products;
        auto found = std::ranges::find(products, op.parts);
        auto index = static_cast<std::size_t>(found - products.begin());
        if (found == products.end())
            products.push_back(op.parts);
        return encode_index(Opcode::make_product, index, products.size(), span);
    }

    Result<Instruction> encode(const lir::Uninitialized&, Span span) const {
        return Instruction{Opcode::uninitialized, 0, span};
    }

    Result<Instruction> encode(const lir::MakeSlice& op, Span span) const {
        return Instruction{Opcode::make_slice, op.lower | (op.upper << 1), span};
    }

    Result<Instruction> encode(const lir::Length&, Span span) const {
        return Instruction{Opcode::length, 0, span};
    }

    Result<Instruction> encode(const lir::Address& op, Span span) const {
        auto count = op.is_static ? static_count : fn.slots;
        if (op.slot >= count || op.slot > 0x7fffffff || op.depth > 0x3fffffff)
            return Diag{DiagId::invalid_operation, span, "address operand exceeds ISVM range"};
        AddressOperand operand{static_cast<std::uint32_t>(op.slot),
                               static_cast<std::uint32_t>(op.depth), op.writable, op.is_static};
        return Instruction{Opcode::address, operand.encode(), span};
    }

    Result<Instruction> encode(const lir::OffsetAddress& op, Span span) const {
        return Instruction{Opcode::offset_address, static_cast<std::int64_t>(op.depth), span};
    }

    Result<Instruction> encode(const lir::ReadOnlyAddress&, Span span) const {
        return Instruction{Opcode::read_only_address, 0, span};
    }

    Result<Instruction> encode(const lir::UnionAccess& op, Span span) const {
        constexpr Opcode operations[] = {Opcode::make_union, Opcode::read_union,
                                          Opcode::write_union, Opcode::address_union_member};
        auto opcode = operations[static_cast<std::size_t>(op.operation)];
        return Instruction{opcode, ArrayOperand{op.depth, op.member}.encode(), span};
    }

    Result<Instruction> encode(const lir::ReadPointer&, Span span) const {
        return Instruction{Opcode::read_pointer, 0, span};
    }

    Result<Instruction> encode(const lir::WritePointer&, Span span) const {
        return Instruction{Opcode::write_pointer, 0, span};
    }

    Result<Instruction> encode(const lir::Initialized& op, Span span) const {
        auto address = encode(lir::Address{op.slot, op.depth, false, false}, span);
        if (!address)
            return address.error();
        return Instruction{Opcode::initialized, address->operand, span};
    }

    Result<Instruction> encode(const lir::CloseLocal& op, Span span) const {
        return encode_index(Opcode::close_local, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::ArrayGet&, Span span) const {
        return Instruction{Opcode::array_get, 0, span};
    }

    Result<Instruction> encode(const lir::ArraySet& op, Span span) const {
        return Instruction{Opcode::array_set, static_cast<std::int64_t>(op.depth), span};
    }

    Result<Instruction> encode(const lir::FnValue& op, Span span) const {
        if (op.captures.empty())
            return encode_index(Opcode::constant_fn, op.fn, fn_count, span);

        if (op.fn >= fn_count || std::ranges::any_of(op.captures, [&](auto slot) {
                return slot >= fn.slots;
            }))
            return Diag{DiagId::invalid_operation, span, "invalid closure layout"};

        auto index = artifact.closures.size();
        artifact.closures.push_back({op.fn, op.captures});
        return encode_index(Opcode::make_closure, index, artifact.closures.size(), span);
    }

    Result<Instruction> encode(const lir::IndirectCall& op, Span span) const {
        return Instruction{Opcode::call_indirect, static_cast<std::int64_t>(op.arguments), span};
    }

    Result<Instruction> encode(const lir::FnCall& op, Span span) const {
        return encode_index(Opcode::call, op.fn, fn_count, span);
    }

    Result<Instruction> encode(const lir::MarkStack& op, Span span) const {
        return encode_index(Opcode::mark_stack, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::UnwindStack& op, Span span) const {
        auto opcode = op.keep_value ? Opcode::unwind_value : Opcode::unwind_stack;
        return encode_index(opcode, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::Return& op, Span span) const {
        switch (op.type) {
            case ValueType::i64:
                return Instruction{Opcode::ret_i64, 0, span};
            case ValueType::i32:
                return Instruction{Opcode::ret_i32, 0, span};
            case ValueType::boolean:
                return Instruction{Opcode::ret_bool, 0, span};
            case ValueType::str:
                return Instruction{Opcode::ret_str, 0, span};
            case ValueType::array:
            case ValueType::product:
            case ValueType::slice:
                return Instruction{Opcode::ret_array, 0, span};
            case ValueType::union_:
                return Instruction{Opcode::ret_union, 0, span};
            case ValueType::fn:
                return Instruction{Opcode::ret_fn, 0, span};
            case ValueType::pointer:
                return Instruction{Opcode::ret_pointer, 0, span};
            case ValueType::unit:
                return Instruction{Opcode::ret_unit, 0, span};
            case ValueType::character:
                return Instruction{Opcode::ret_number, static_cast<std::int64_t>(op.type), span};
            case ValueType::never:
            case ValueType::unavailable:
                break;
            default:
                if (is_number(op.type))
                    return Instruction{Opcode::ret_number, static_cast<std::int64_t>(op.type), span};
        }
        return Diag{DiagId::invalid_operation, span, "unsupported return type"};
    }

public:
    Codegen(const lir::Fn& fn, const lir::Module& module, Artifact& artifact)
        : fn(fn), fn_count(module.fns.size()), static_count(module.static_initializers.size()),
          artifact(artifact) {}

    Result<VmFn> generate() const {
        VmFn vm_fn{fn.slots, {}, fn.parameters, fn.captures};
        auto& code = vm_fn.instream;
        if (fn.blocks.empty())
            return Diag{DiagId::invalid_operation, {}, "LIR function has no entry block"};
        auto capacity = fn.blocks.size();
        for (const auto& block : fn.blocks)
            capacity += block.code.size();
        code.reserve(capacity);

        struct JumpFixup {
            std::size_t instruction;
            lir::BlockId target;
        };
        std::vector<std::optional<std::size_t>> offsets(fn.blocks.size());
        std::vector<JumpFixup> fixups;
        auto jump = [&](Opcode opcode, lir::BlockId target, Span span) {
            fixups.push_back({code.size(), target});
            code.push_back({opcode, 0, span});
        };

        for (std::size_t i = 0; i < fn.blocks.size(); ++i) {
            const auto& block = fn.blocks[i];
            const auto index = static_cast<std::size_t>(block.id);
            if (!block.terminator)
                return Diag{DiagId::invalid_operation, block.code.empty() ? Span{} : block.code.back().span,
                            "LIR block has no terminator"};
            const auto& terminator = *block.terminator;
            if (index >= offsets.size() || offsets[index])
                return Diag{DiagId::invalid_operation, terminator.span, "invalid LIR block ID"};
            offsets[index] = code.size();

            for (const auto& instruction : block.code) {
                auto ins = std::visit([&](const auto& op) { return encode(op, instruction.span); },
                                      instruction.op);
                if (!ins)
                    return ins.error();
                code.push_back(*ins);
            }

            const auto next = i + 1 < fn.blocks.size() ? std::optional{fn.blocks[i + 1].id}
                                                       : std::nullopt;
            const auto span = terminator.span;
            if (const auto* edge = std::get_if<lir::Jump>(&terminator.op)) {
                if (edge->target != next)
                    jump(Opcode::jump, edge->target, span);
            } else if (const auto* branch = std::get_if<lir::Branch>(&terminator.op)) {
                jump(Opcode::jump_false, branch->alternative, span);
                if (branch->consequent != next)
                    jump(Opcode::jump, branch->consequent, span);
            } else if (const auto* result = std::get_if<lir::Return>(&terminator.op)) {
                auto ins = encode(*result, span);
                if (!ins)
                    return ins.error();
                code.push_back(*ins);
            } else {
                // Reuse the VM's assertion trap if execution reaches an unreachable block end.
                code.push_back({Opcode::constant, 0, span});
                code.push_back({Opcode::assert_, 0, span});
            }
        }
        for (const auto& fixup : fixups) {
            auto& ins = code[fixup.instruction];
            const auto target = static_cast<std::size_t>(fixup.target);
            if (target >= offsets.size() || !offsets[target])
                return Diag{DiagId::invalid_operation, ins.span, "branch targets an invalid LIR block"};
            auto encoded = encode_index(ins.opcode, *offsets[target], code.size(), ins.span);
            if (!encoded)
                return encoded.error();
            ins = *encoded;
        }
        return vm_fn;
    }
};
} // namespace

Result<Artifact> codegen(const lir::Module& module) {
    Artifact artifact;
    auto     entry = Codegen(module.entry, module, artifact).generate();
    if (!entry)
        return entry.error();

    artifact.entry = std::move(entry).value();
    for (const auto& initial : module.static_initializers)
        artifact.static_initializers.push_back(encode_scalar(initial, artifact.strings));

    artifact.fns.reserve(module.fns.size());
    for (const auto& fn : module.fns) {
        auto vm_fn = Codegen(fn, module, artifact).generate();
        if (!vm_fn)
            return vm_fn.error();
        artifact.fns.push_back(std::move(vm_fn).value());
    }
    artifact.native_exports = module.native_exports;
    return artifact;
}
} // namespace islang
