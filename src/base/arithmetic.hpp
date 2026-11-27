#pragma once
#include <cstdint>
#include <limits>
#include <variant>

namespace islang {
enum class BinaryOp { add, subtract, multiply, divide };
using ArithmeticResult = std::variant<std::int32_t, const char*>;
inline ArithmeticResult calculate(BinaryOp op, std::int32_t left, std::int32_t right) {
    std::int64_t a = left, b = right;
    std::int64_t result{};
    switch (op) {
    case BinaryOp::add: result = a + b; break;
    case BinaryOp::subtract: result = a - b; break;
    case BinaryOp::multiply: result = a * b; break;
    case BinaryOp::divide:
        if (!b) return "division by zero";
        result = a / b;
        break;
    }
    if (result < std::numeric_limits<std::int32_t>::min() || result > std::numeric_limits<std::int32_t>::max())
        return "i32 overflow";
    return static_cast<std::int32_t>(result);
}
}
