#pragma once
#include "base/value.hpp"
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
    ret_unit,
    make_array,
    array_get,
    array_set,
    ret_array,
    ret_number,
    constant_bits
};

struct Instruction {
    Opcode       opcode;
    std::int64_t operand;
    Span         span;
};

struct ArrayOperand {
    std::uint64_t count;
    ValueType     element;

    static constexpr unsigned element_bits = 8;

    std::int64_t encode() const {
        return (static_cast<std::int64_t>(count) << element_bits) |
               static_cast<std::int64_t>(element);
    }

    static ArrayOperand decode(std::int64_t operand) {
        constexpr auto element_mask = (1u << element_bits) - 1;
        return {static_cast<std::uint64_t>(operand) >> element_bits,
                static_cast<ValueType>(operand & element_mask)};
    }
};

} // namespace islang
