#pragma once

#include <cstdint>
#include <array>
#include <compare>
#include <string>
#include <string_view>
#include <variant>

namespace islang {
enum class ValueType {
    i32, i64, boolean, str, array, unit, never, unavailable,
    i8, i16, u8, u16, u32, u64, isize, usize, f32, f64
};

struct Number {
    ValueType     type;
    std::uint64_t bits;

    auto operator<=>(const Number&) const = default;
};

using Scalar = std::variant<Number, bool, std::string>;

inline constexpr std::array numeric_types{
    ValueType::i8, ValueType::i16, ValueType::i32, ValueType::i64,
    ValueType::u8, ValueType::u16, ValueType::u32, ValueType::u64,
    ValueType::isize, ValueType::usize, ValueType::f32, ValueType::f64,
};
inline constexpr std::array<std::string_view, numeric_types.size()> numeric_names{
    "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "isize", "usize", "f32", "f64",
};

constexpr std::string_view number_name(ValueType type) {
    for (std::size_t i = 0; i < numeric_types.size(); ++i)
        if (numeric_types[i] == type)
            return numeric_names[i];
    return {};
}

constexpr bool is_float(ValueType type) {
    return type == ValueType::f32 || type == ValueType::f64;
}

constexpr bool is_number(ValueType type) {
    return !number_name(type).empty();
}

constexpr bool is_integer(ValueType type) {
    return is_number(type) && !is_float(type);
}

constexpr bool is_scalar(ValueType type) {
    return is_number(type) || type == ValueType::boolean || type == ValueType::str;
}

constexpr bool is_stored_value(ValueType type) {
    return is_scalar(type) || type == ValueType::array;
}
} // namespace islang
