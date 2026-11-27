#pragma once
#include "diagnostics/diagnostic.hpp"
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
enum class Opcode {
    constant,
    load,
    store,
    add,
    sub,
    mul,
    div,
    rem,
    compare,
    jump_false,
    jump,
    drop,
    call,
    ret_bool,
    ret_i32,
    ret_unit
};

struct Instruction {
    Opcode       opcode;
    std::int32_t operand;
    SourceSpan   span;
};

struct Routine {
    std::size_t              slots{};
    std::vector<Instruction> code;
    std::size_t              parameters{};
};

struct Program {
    Routine              entry;
    std::vector<Routine> functions;
};

using RunResult = std::variant<std::monostate, std::int32_t, bool, Diagnostic>;
[[nodiscard]] RunResult execute(const Program& program);
void                    disassemble(const Program& program, std::ostream& output);
} // namespace islang
