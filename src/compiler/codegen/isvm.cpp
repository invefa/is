#include "codegen.hpp"
#include <limits>

namespace islang {
namespace {
Result<Instruction> encode_index(Opcode opcode, std::size_t index, std::size_t count, Span span) {
    if (index >= count || index > std::numeric_limits<std::int32_t>::max())
        return Diag{DiagId::invalid_operation, span, "instruction operand exceeds ISVM range"};
    return Instruction{opcode, static_cast<std::int32_t>(index), span};
}

class Codegen {
    const lir::Fn& fn;
    std::size_t    function_count;

    Result<Instruction> encode(const lir::Push& op, Span span) const {
        auto operand =
            std::visit([](auto value) { return static_cast<std::int32_t>(value); }, op.value);
        return Instruction{Opcode::constant, operand, span};
    }

    Result<Instruction> encode(const lir::LdV& op, Span span) const {
        return encode_index(Opcode::load, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::StV& op, Span span) const {
        return encode_index(Opcode::store, op.slot, fn.slots, span);
    }

    Result<Instruction> encode(const lir::BinOp& op, Span span) const {
        switch (op.op) {
            case BinaryOp::add:
                return Instruction{Opcode::add, 0, span};
            case BinaryOp::subtract:
                return Instruction{Opcode::sub, 0, span};
            case BinaryOp::multiply:
                return Instruction{Opcode::mul, 0, span};
            case BinaryOp::divide:
                return Instruction{Opcode::div, 0, span};
            case BinaryOp::remainder:
                return Instruction{Opcode::rem, 0, span};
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

    Result<Instruction> encode(const lir::Drop&, Span span) const {
        return Instruction{Opcode::drop, 0, span};
    }

    Result<Instruction> encode(const lir::FnCall& op, Span span) const {
        return encode_index(Opcode::call, op.function, function_count, span);
    }

    Result<Instruction> encode(const lir::Return& op, Span span) const {
        switch (op.type) {
            case ValueType::i32:
                return Instruction{Opcode::ret_i32, 0, span};
            case ValueType::boolean:
                return Instruction{Opcode::ret_bool, 0, span};
            case ValueType::unit:
                return Instruction{Opcode::ret_unit, 0, span};
            case ValueType::unavailable:
                break;
        }
        return Diag{DiagId::invalid_operation, span, "unsupported return type"};
    }

public:
    Codegen(const lir::Fn& fn, std::size_t function_count)
        : fn(fn), function_count(function_count) {}

    Result<VmFunction> generate() const {
        VmFunction function{fn.slots, {}, fn.parameters};
        function.instream.reserve(fn.code.size());

        // ISVM currently encodes each LIR operation as one instruction.
        // Therefore target indices can be copied without relocations.
        for (const auto& lir : fn.code) {
            auto ins = std::visit([&](const auto& op) { return encode(op, lir.span); }, lir.op);
            if (!ins)
                return ins.error();
            function.instream.push_back(*ins);
        }
        return function;
    }
};
} // namespace

Result<Artifact> codegen(const lir::Module& module) {
    auto count = module.functions.size();
    auto entry = Codegen(module.entry, count).generate();
    if (!entry)
        return entry.error();

    Artifact artifact{std::move(entry).value(), {}};
    artifact.functions.reserve(count);
    for (const auto& fn : module.functions) {
        auto function = Codegen(fn, count).generate();
        if (!function)
            return function.error();
        artifact.functions.push_back(std::move(function).value());
    }
    return artifact;
}
} // namespace islang
