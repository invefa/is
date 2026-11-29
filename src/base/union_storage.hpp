#pragma once

#include "value.hpp"
#include <algorithm>
#include <optional>

namespace islang {
// Each member starts at byte zero, with the least significant byte first.
struct UnionStorage {
    std::uint64_t bits{};
    unsigned      initialized{};

    bool write(ValueType type, std::uint64_t value) {
        auto size = representation_bytes(type);
        if (size == 0 || (type == ValueType::boolean && value > 1))
            return false;
        auto mask = byte_mask(size);
        bits = (bits & ~mask) | (value & mask);
        initialized = std::max(initialized, size);
        return true;
    }

    std::optional<std::uint64_t> read(ValueType type) const {
        auto size = representation_bytes(type);
        if (size == 0 || size > initialized)
            return {};
        auto mask = byte_mask(size);
        auto value = bits & mask;
        if (type == ValueType::boolean && value > 1)
            return {};
        if ((type == ValueType::i8 || type == ValueType::i16 || type == ValueType::i32) &&
            (value & (std::uint64_t{1} << (8 * size - 1))) != 0)
            value |= ~mask;
        return value;
    }

private:
    static constexpr std::uint64_t byte_mask(unsigned size) {
        return size == 8 ? UINT64_MAX : (std::uint64_t{1} << (8 * size)) - 1;
    }
};
} // namespace islang
