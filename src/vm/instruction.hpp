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
    constant_bits,
    make_product,
    make_slice,
    length,
    address,
    offset_address,
    read_pointer,
    write_pointer,
    close_local,
    ret_pointer,
    make_union,
    read_union,
    write_union,
    ret_union,
    bit_op,
    initialized,
    constant_fn,
    call_indirect,
    ret_fn,
    make_closure,
    span_stride,
    uninitialized,
    address_union_member,
    read_only_address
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

struct AddressOperand {
    std::uint32_t slot, depth;
    bool writable, is_static;

    std::int64_t encode() const {
        return (static_cast<std::int64_t>(depth) << 33) |
               (static_cast<std::int64_t>(slot) << 2) |
               (static_cast<std::int64_t>(is_static) << 1) | static_cast<std::int64_t>(writable);
    }

    static AddressOperand decode(std::int64_t operand) {
        return {static_cast<std::uint32_t>((operand >> 2) & 0x7fffffff),
                static_cast<std::uint32_t>(operand >> 33),
                (operand & 1) != 0, (operand & 2) != 0};
    }
};

} // namespace islang
