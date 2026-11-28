#pragma once
#include "compiler/lexer/location.hpp"
#include <cstdint>

namespace islang {
enum class Opcode {
    constant,
    constant_i64,
    constant_str,
    load,
    store,
    load_static,
    store_static,
    add,
    sub,
    mul,
    div,
    rem,
    compare,
    jump_false,
    jump,
    drop,
    assert_,
    mark_stack,
    unwind_stack,
    unwind_value,
    call,
    ret_bool,
    ret_i32,
    ret_i64,
    ret_str,
    ret_unit
};

struct Instruction {
    Opcode       opcode;
    std::int64_t operand;
    Span         span;
};

} // namespace islang
