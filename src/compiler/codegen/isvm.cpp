#include "codegen.hpp"
#include <algorithm>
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
            if constexpr (std::is_integral_v<std::decay_t<decltype(value)>>) {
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

    std::vector<std::string>& strings;

    Result<Instruction> encode(const lir::Push& op, Span span) const {
        auto opcode = Opcode::constant;
        if (std::holds_alternative<std::int64_t>(op.value))
            opcode = Opcode::constant_i64;
        if (std::holds_alternative<std::string>(op.value))
            opcode = Opcode::constant_str;
        return Instruction{opcode, encode_scalar(op.value, strings), span};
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
        if (!is_integer(op.type))
            return Diag{DiagId::invalid_operation, span,
                        "binary operation requires an integer type"};
        auto wide = op.type == ValueType::i64;
        switch (op.op) {
            case BinaryOp::add:
                return Instruction{Opcode::add, wide, span};
            case BinaryOp::subtract:
                return Instruction{Opcode::sub, wide, span};
            case BinaryOp::multiply:
                return Instruction{Opcode::mul, wide, span};
            case BinaryOp::divide:
                return Instruction{Opcode::div, wide, span};
            case BinaryOp::remainder:
                return Instruction{Opcode::rem, wide, span};
        }
        return Diag{DiagId::invalid_operation, span, "unsupported binary operation"};
    }

    Result<Instruction> encode(const lir::Compare& op, Span span) const {
        return Instruction{Opcode::compare, static_cast<std::int32_t>(op.op), span};
    }

    Result<Instruction> encode(const lir::Jump& op, Span span) const {
        return encode_index(Opcode::jump, op.target, fn.code.size(), span);
    }

    Result<Instruction> encode(const lir::JumpFalse& op, Span span) const {
        return encode_index(Opcode::jump_false, op.target, fn.code.size(), span);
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

    Result<Instruction> encode(const lir::ArrayGet&, Span span) const {
        return Instruction{Opcode::array_get, 0, span};
    }

    Result<Instruction> encode(const lir::ArraySet& op, Span span) const {
        return Instruction{Opcode::array_set, static_cast<std::int64_t>(op.depth), span};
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
                return Instruction{Opcode::ret_array, 0, span};
            case ValueType::unit:
                return Instruction{Opcode::ret_unit, 0, span};
            case ValueType::never:
            case ValueType::unavailable:
                break;
        }
        return Diag{DiagId::invalid_operation, span, "unsupported return type"};
    }

public:
    Codegen(const lir::Fn& fn, const lir::Module& module, std::vector<std::string>& strings)
        : fn(fn), fn_count(module.fns.size()), static_count(module.static_initializers.size()),
          strings(strings) {}

    Result<VmFn> generate() const {
        VmFn vm_fn{fn.slots, {}, fn.parameters};
        vm_fn.instream.reserve(fn.code.size());

        // ISVM currently encodes each LIR operation as one instruction.
        // Therefore target indices can be copied without relocations.
        for (const auto& lir : fn.code) {
            auto ins = std::visit([&](const auto& op) { return encode(op, lir.span); }, lir.op);
            if (!ins)
                return ins.error();
            vm_fn.instream.push_back(*ins);
        }
        return vm_fn;
    }
};
} // namespace

Result<Artifact> codegen(const lir::Module& module) {
    Artifact artifact;
    auto     entry = Codegen(module.entry, module, artifact.strings).generate();
    if (!entry)
        return entry.error();

    artifact.entry = std::move(entry).value();
    for (const auto& initial : module.static_initializers)
        artifact.static_initializers.push_back(encode_scalar(initial, artifact.strings));

    artifact.fns.reserve(module.fns.size());
    for (const auto& fn : module.fns) {
        auto vm_fn = Codegen(fn, module, artifact.strings).generate();
        if (!vm_fn)
            return vm_fn.error();
        artifact.fns.push_back(std::move(vm_fn).value());
    }
    return artifact;
}
} // namespace islang
