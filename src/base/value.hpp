#pragma once

#include <cstdint>
#include <string>
#include <variant>

namespace islang {
using Scalar = std::variant<std::int32_t, std::int64_t, bool, std::string>;

enum class ValueType { i32, i64, boolean, str, array, unit, never, unavailable };

constexpr bool is_integer(ValueType type) {
    return type == ValueType::i32 || type == ValueType::i64;
}

constexpr bool is_scalar(ValueType type) {
    return is_integer(type) || type == ValueType::boolean || type == ValueType::str;
}

constexpr bool is_stored_value(ValueType type) {
    return is_scalar(type) || type == ValueType::array;
}
} // namespace islang
