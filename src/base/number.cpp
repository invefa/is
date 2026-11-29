#include "arithmetic.hpp"
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <type_traits>

namespace islang {
namespace {
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

template<class F>
auto with_number(ValueType type, F op) {
    switch (type) {
        case ValueType::i8:    return op(std::int8_t{});
        case ValueType::i16:   return op(std::int16_t{});
        case ValueType::i32:   return op(std::int32_t{});
        case ValueType::i64:
        case ValueType::isize: return op(std::int64_t{});
        case ValueType::u8:    return op(std::uint8_t{});
        case ValueType::u16:   return op(std::uint16_t{});
        case ValueType::u32:   return op(std::uint32_t{});
        case ValueType::u64:
        case ValueType::usize: return op(std::uint64_t{});
        case ValueType::f32:   return op(float{});
        case ValueType::f64:   return op(double{});
        default:               std::abort();
    }
}

template<class T>
Number encode(ValueType type, T value) {
    if constexpr (std::is_same_v<T, float>)
        return {type, std::bit_cast<std::uint32_t>(value)};
    else if constexpr (std::is_same_v<T, double>)
        return {type, std::bit_cast<std::uint64_t>(value)};
    else
        return {type, static_cast<std::uint64_t>(value)};
}

template<class T>
T decode(Number value) {
    if constexpr (std::is_same_v<T, float>)
        return std::bit_cast<float>(static_cast<std::uint32_t>(value.bits));
    else if constexpr (std::is_same_v<T, double>)
        return std::bit_cast<double>(value.bits);
    else
        return static_cast<T>(value.bits);
}
}

std::optional<Number> parse_number(std::string_view text, ValueType type) {
    return with_number(type, [&](auto value) -> std::optional<Number> {
        auto end = text.data() + text.size();
        auto status = std::from_chars(text.data(), end, value);
        if (status.ptr != end || status.ec != std::errc{})
            return {};
        return encode(type, value);
    });
}

std::variant<Number, std::string> calculate(BinaryOp op, Number left, Number right) {
    return with_number(left.type, [&](auto value) -> std::variant<Number, std::string> {
        using T = decltype(value);
        auto a = decode<T>(left);
        auto b = decode<T>(right);
        if constexpr (std::is_floating_point_v<T>) {
            switch (op) {
                case BinaryOp::add:      return encode(left.type, a + b);
                case BinaryOp::subtract: return encode(left.type, a - b);
                case BinaryOp::multiply: return encode(left.type, a * b);
                case BinaryOp::divide:   return encode(left.type, a / b);
                case BinaryOp::remainder: return encode(left.type, std::fmod(a, b));
            }
            return std::string("invalid arithmetic operation");
        } else {
            auto overflow = std::string(number_name(left.type)) + " overflow";
            auto result = calculate(op, a, b, overflow);
            if (auto error = std::get_if<std::string_view>(&result))
                return std::string(*error);
            return encode(left.type, std::get<T>(result));
        }
    });
}

bool compare(Relation op, Number left, Number right) {
    return with_number(left.type, [&](auto value) {
        using T = decltype(value);
        return compare(op, decode<T>(left), decode<T>(right));
    });
}

std::optional<std::int64_t> integer_value(Number value) {
    if (!is_integer(value.type))
        return {};
    return with_number(value.type, [&](auto kind) -> std::optional<std::int64_t> {
        using T = decltype(kind);
        if constexpr (std::is_unsigned_v<T>) {
            if (value.bits > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                return {};
        }
        return static_cast<std::int64_t>(decode<T>(value));
    });
}

std::string number_text(Number value) {
    return with_number(value.type, [&](auto kind) -> std::string {
        char buffer[64];
        using T = decltype(kind);
        auto text = std::to_chars(std::begin(buffer), std::end(buffer), decode<T>(value));
        return {buffer, text.ptr};
    });
}
} // namespace islang
