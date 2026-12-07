#include "codegen.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <ostream>
#include <sstream>

namespace islang {
namespace {
constexpr std::array types{
    "i32", "i64", "boolean", "str", "array", "unit", "never", "unavailable",
    "i8", "i16", "u8", "u16", "u32", "u64", "isize", "usize", "f32", "f64",
    "product", "slice", "pointer", "union", "fn", "character"
};
static_assert(types.size() == static_cast<std::size_t>(ValueType::character) + 1);
constexpr std::array binaries{
    "add", "subtract", "multiply", "divide", "remainder",
    "bit_and", "bit_or", "bit_xor", "shift_left", "shift_right"
};
constexpr std::array relations{"equal", "unequal", "less", "greater", "less_equal", "greater_equal"};

std::string type_name(ValueType type) {
    return std::string("TY_") + types[static_cast<std::size_t>(type)];
}

void enum_constants(std::ostream& out, std::string_view name, std::string_view prefix,
                    std::span<const char* const> items) {
    out << "enum " << name << " { ";
    for (auto item : items)
        out << prefix << item << ", ";
    out << "};\n";
}

std::string scalar(const Scalar& value) {
    if (const auto* number = std::get_if<Number>(&value))
        return "number(" + type_name(number->type) + ", UINT64_C(" + std::to_string(number->bits) + "))";
    if (const auto* truth = std::get_if<bool>(&value))
        return *truth ? "number(TY_boolean, 1)" : "number(TY_boolean, 0)";
    const auto& text = std::get<std::string>(value);
    std::string bytes;
    bytes.reserve(text.size() * 4);
    for (unsigned char byte : text) {
        // Fixed-width octal escapes are independent of the execution character set.
        bytes += '\\';
        bytes += static_cast<char>('0' + (byte >> 6));
        bytes += static_cast<char>('0' + ((byte >> 3) & 7));
        bytes += static_cast<char>('0' + (byte & 7));
    }
    return "string(\"" + bytes + "\", " + std::to_string(text.size()) + ")";
}

constexpr std::string_view runtime =
#include "c_stack_runtime.inc"
;

class CWriter {
    std::ostream& out;
    const lir::Module& module;

    Status operation(const lir::Lir& instruction) {
        out << "    ";
        return std::visit([&](const auto& op) -> Status {
            using Op = std::decay_t<decltype(op)>;
            if constexpr (std::is_same_v<Op, lir::Push>)
                out << "push(&stack, " << scalar(op.value) << ')';
            else if constexpr (std::is_same_v<Op, lir::LdV> || std::is_same_v<Op, lir::LdStatic>)
                out << "push(&stack, checked(*slot_value(&" << (std::is_same_v<Op, lir::LdV> ? "slots" : "globals")
                    << '[' << op.slot << "])))";
            else if constexpr (std::is_same_v<Op, lir::StV> || std::is_same_v<Op, lir::StStatic>)
                out << "*slot_value(&" << (std::is_same_v<Op, lir::StV> ? "slots" : "globals")
                    << '[' << op.slot << "]) = pop(&stack)";
            else if constexpr (std::is_same_v<Op, lir::CloseLocal>)
                out << "close_slot(&slots[" << op.slot << "])";
            else if constexpr (std::is_same_v<Op, lir::Initialized>)
                out << "check_initialized(&stack, *slot_value(&slots[" << op.slot << "]), " << op.depth << ')';
            else if constexpr (std::is_same_v<Op, lir::BinOp>)
                out << "binop(&stack, BIN_" << binaries[static_cast<std::size_t>(op.op)]
                    << ", " << type_name(op.type) << ')';
            else if constexpr (std::is_same_v<Op, lir::Compare>)
                out << "compare(&stack, REL_" << relations[static_cast<std::size_t>(op.op)]
                    << ", " << type_name(op.type) << ')';
            else if constexpr (std::is_same_v<Op, lir::SpanStride>)
                out << "span_stride(&stack, " << type_name(op.type) << ')';
            else if constexpr (std::is_same_v<Op, lir::Drop>)
                out << "(void)pop(&stack)";
            else if constexpr (std::is_same_v<Op, lir::Assert>)
                out << "if (!pop(&stack).bits) trap(\"assertion failed\")";
            else if constexpr (std::is_same_v<Op, lir::MakeArray>)
                out << "aggregate(&stack, TY_array, " << op.count << ", NULL)";
            else if constexpr (std::is_same_v<Op, lir::MakeProduct>) {
                out << "aggregate(&stack, TY_product, " << op.parts.size() << ", ";
                if (op.parts.empty()) {
                    out << "NULL";
                } else {
                    out << "(const enum Type[]){";
                    for (auto part : op.parts)
                        out << type_name(part) << ", ";
                    out << '}';
                }
                out << ')';
            } else if constexpr (std::is_same_v<Op, lir::Uninitialized>)
                out << "push(&stack, number(TY_unavailable, 0))";
            else if constexpr (std::is_same_v<Op, lir::MakeSlice>)
                out << "slice(&stack, " << op.lower << ", " << op.upper << ')';
            else if constexpr (std::is_same_v<Op, lir::Length>)
                out << "{ size_t length = pop(&stack).length; push(&stack, number(TY_usize, length)); }";
            else if constexpr (std::is_same_v<Op, lir::ArrayGet>)
                out << "get_item(&stack)";
            else if constexpr (std::is_same_v<Op, lir::ArraySet>)
                out << "set_item(&stack, " << op.depth << ')';
            else if constexpr (std::is_same_v<Op, lir::FnCall>)
                out << "collect_result(&stack, fn_" << op.fn << "(take(&stack, "
                    << module.fns[op.fn].parameters << ")))";
            else if constexpr (std::is_same_v<Op, lir::FnValue>) {
                if (!op.captures.empty())
                    return Diag{DiagId::invalid_operation, instruction.span,
                                "C backend does not support closure captures"};
                out << "push(&stack, number(TY_fn, " << op.fn << "))";
            } else if constexpr (std::is_same_v<Op, lir::IndirectCall>)
                out << "indirect_call(&stack, " << op.arguments << ')';
            else if constexpr (std::is_same_v<Op, lir::MarkStack>)
                out << "slots[" << op.slot << "].value = number(TY_usize, stack.size)";
            else if constexpr (std::is_same_v<Op, lir::UnwindStack>)
                out << "unwind(&stack, (size_t)slots[" << op.slot << "].value.bits, " << op.keep_value << ')';
            else if constexpr (std::is_same_v<Op, lir::Address>)
                out << "address(&stack, &" << (op.is_static ? "globals" : "slots") << '['
                    << op.slot << "], " << op.depth << ", " << op.writable << ')';
            else if constexpr (std::is_same_v<Op, lir::OffsetAddress>)
                out << "offset_address(&stack, " << op.depth << ')';
            else if constexpr (std::is_same_v<Op, lir::ReadOnlyAddress>)
                out << "stack.items[stack.size - 1].bits = 0";
            else if constexpr (std::is_same_v<Op, lir::ReadPointer> || std::is_same_v<Op, lir::WritePointer>)
                out << "indirect(&stack, " << std::is_same_v<Op, lir::WritePointer> << ')';
            else if constexpr (std::is_same_v<Op, lir::UnionAccess>)
                return Diag{DiagId::invalid_operation, instruction.span, "C backend does not support union storage"};
            else
                return Diag{DiagId::invalid_operation, instruction.span, "unsupported C backend operation"};
            out << ";\n";
            return std::monostate{};
        }, instruction.op);
    }

    void terminator(const lir::Terminator& term, std::size_t slots) {
        std::visit([&](const auto& op) {
            using Op = std::decay_t<decltype(op)>;
            if constexpr (std::is_same_v<Op, lir::Jump>)
                out << "    goto block_" << static_cast<std::size_t>(op.target) << ";\n";
            else if constexpr (std::is_same_v<Op, lir::Branch>)
                out << "    if (pop(&stack).bits) goto block_" << static_cast<std::size_t>(op.consequent)
                    << ";\n    goto block_" << static_cast<std::size_t>(op.alternative) << ";\n";
            else if constexpr (std::is_same_v<Op, lir::Return>) {
                out << "    { Value result = " << (op.type == ValueType::unit ? "number(TY_unit, 0)" : "pop(&stack)")
                    << "; free(stack.items);";
                if (slots)
                    out << " for (size_t i = 0; i < " << slots << "; ++i) close_slot(&slots[i]);";
                out << " return result; }\n";
            } else
                out << "    trap(\"unreachable code executed\");\n";
        }, term.op);
    }

    Status function(std::string_view name, const lir::Fn& function) {
        out << "static Value " << name << "(const Value *args) {\n    Stack stack = {0};\n"
            << "    Slot slots[" << std::max<std::size_t>(function.slots, 1) << "];\n"
            << "    (void)args; (void)slots; (void)stack;\n";
        if (function.slots)
            out << "    for (size_t i = 0; i < " << function.slots
                << "; ++i) slots[i] = (Slot){.value = number(TY_unavailable, 0)};\n";
        if (function.parameters)
            out << "    for (size_t i = 0; i < " << function.parameters << "; ++i) slots[i].value = args[i];\n";
        out << "    goto block_" << static_cast<std::size_t>(function.blocks.front().id) << ";\n";
        for (const auto& block : function.blocks) {
            out << "block_" << static_cast<std::size_t>(block.id) << ":\n";
            for (const auto& instruction : block.code)
                if (auto status = operation(instruction); !status)
                    return status;
            if (block.terminator)
                terminator(*block.terminator, function.slots);
            else
                out << "    trap(\"unterminated block\");\n";
        }
        out << "}\n";
        return std::monostate{};
    }

public:
    CWriter(std::ostream& out, const lir::Module& module) : out(out), module(module) {}

    Status write() {
        out << "/* Generated by isc --emit-c-stack. */\n";
        enum_constants(out, "Type", "TY_", types);
        enum_constants(out, "Binary", "BIN_", binaries);
        enum_constants(out, "Relation", "REL_", relations);
        out << runtime;
        if (!module.static_initializers.empty())
            out << "static Slot globals[" << module.static_initializers.size() << "];\n";
        for (std::size_t i = 0; i < module.fns.size(); ++i)
            out << "static Value fn_" << i << "(const Value *args);\n";
        out << R"IS_C(
static inline void collect_result(Stack *stack, Value result) {
    if (result.type != TY_unit)
        push(stack, result);
}

static inline void indirect_call(Stack *stack, size_t count) {
    const Value *inputs = take(stack, count + 1);
    switch (inputs[0].bits) {
)IS_C";
        for (std::size_t i = 0; i < module.fns.size(); ++i)
            out << "        case " << i << ": if (count == " << module.fns[i].parameters
                << ") { collect_result(stack, fn_" << i << "(inputs + 1)); return; } break;\n";
        out << "        default: break;\n    }\n    trap(\"invalid indirect call\");\n}\n";

        for (std::size_t i = 0; i < module.fns.size(); ++i)
            if (auto status = function("fn_" + std::to_string(i), module.fns[i]); !status)
                return status;
        if (auto status = function("entry", module.entry); !status)
            return status;
        out << "\nint main(void) {\n    if (atexit(release_allocations) != 0) trap(\"cannot register cleanup\");\n";
        for (std::size_t i = 0; i < module.static_initializers.size(); ++i)
            out << "    globals[" << i << "].value = " << scalar(module.static_initializers[i]) << ";\n";
        out << "    render(entry(NULL), 0);\n    putchar('\\n');\n    return 0;\n}\n";
        return std::monostate{};
    }
};
} // namespace

Status codegen_c(const lir::Module& module, std::ostream& output, Span end) {
    if (!module.native_exports.empty())
        return Diag{DiagId::invalid_operation, end, "C backend does not support native export declarations"};
    return CWriter(output, module).write();
}
} // namespace islang
