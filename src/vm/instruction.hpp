#pragma once
#include "compiler/lexer/location.hpp"
#include <cstdint>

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
    Span         span;
};

} // namespace islang
