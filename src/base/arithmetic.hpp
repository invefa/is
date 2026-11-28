#pragma once
#include <cstdint>
#include <limits>
#include <variant>

namespace islang {
enum class Relation { equal, unequal, less, greater, less_equal, greater_equal };

constexpr bool compare(Relation op, std::int64_t left, std::int64_t right) {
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
enum class BinaryOp { add, subtract, multiply, divide, remainder };

template <class Int> std::variant<Int, const char*> calculate(BinaryOp op, Int a, Int b) {
    const char* overflow = sizeof(Int) == sizeof(std::int64_t) ? "i64 overflow" : "i32 overflow";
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
            if (a == std::numeric_limits<Int>::min() && b == -1)
                return overflow;
            return static_cast<Int>(a / b);
        case BinaryOp::remainder:
            if (!b)
                return "remainder by zero";
            if (b == -1)
                return Int{0};
            return static_cast<Int>(a % b);
    }
    return "invalid arithmetic operation";
}
} // namespace islang
