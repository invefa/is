#pragma once
#include "value.hpp"
#include <cstdint>
#include <limits>
#include <optional>
#include <variant>

namespace islang {
enum class Relation { equal, unequal, less, greater, less_equal, greater_equal };

template<class T>
constexpr bool compare(Relation op, T left, T right) {
    switch (op) {
        case Relation::equal:
            return left == right;
        case Relation::unequal:
            return left != right;
        case Relation::less:
            return left < right;
        case Relation::greater:
            return left > right;
        case Relation::less_equal:
            return left <= right;
        case Relation::greater_equal:
            return left >= right;
    }
    return false;
}
enum class BinaryOp {
    add, subtract, multiply, divide, remainder,
    bit_and, bit_or, bit_xor, shift_left, shift_right
};

constexpr std::optional<BinaryOp> binary_op(std::string_view token) {
    if (token == "+") return BinaryOp::add;
    if (token == "-") return BinaryOp::subtract;
    if (token == "*") return BinaryOp::multiply;
    if (token == "/") return BinaryOp::divide;
    if (token == "%") return BinaryOp::remainder;
    if (token == "&") return BinaryOp::bit_and;
    if (token == "|") return BinaryOp::bit_or;
    if (token == "xor") return BinaryOp::bit_xor;
    if (token == "<<") return BinaryOp::shift_left;
    if (token == ">>") return BinaryOp::shift_right;
    return {};
}

constexpr bool bitwise(BinaryOp op) {
    return op >= BinaryOp::bit_and;
}

constexpr bool shifting(BinaryOp op) {
    return op == BinaryOp::shift_left || op == BinaryOp::shift_right;
}

template <class Int> std::variant<Int, std::string_view> calculate(
    BinaryOp op, Int a, Int b, std::string_view overflow) {
    Int         result{};
    switch (op) {
        case BinaryOp::add:
            if (__builtin_add_overflow(a, b, &result))
                return overflow;
            return result;
        case BinaryOp::subtract:
            if (__builtin_sub_overflow(a, b, &result))
                return overflow;
            return result;
        case BinaryOp::multiply:
            if (__builtin_mul_overflow(a, b, &result))
                return overflow;
            return result;
        case BinaryOp::divide:
            if (!b)
                return "division by zero";
            if constexpr (std::numeric_limits<Int>::is_signed)
                if (a == std::numeric_limits<Int>::min() && b == -1)
                    return overflow;
            return static_cast<Int>(a / b);
        case BinaryOp::remainder:
            if (!b)
                return "remainder by zero";
            if constexpr (std::numeric_limits<Int>::is_signed)
                if (b == -1)
                    return Int{0};
            return static_cast<Int>(a % b);
        default:
            break;
    }
    return "invalid arithmetic operation";
}

std::optional<Number> parse_number(std::string_view text, ValueType type);
std::variant<Number, std::string> calculate(BinaryOp op, Number left, Number right);
bool compare(Relation op, Number left, Number right);
bool on_stride(Number high, Number low, std::uint64_t stride);
std::optional<std::int64_t> integer_value(Number value);
std::string number_text(Number value);
} // namespace islang
