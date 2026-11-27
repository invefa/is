#pragma once
#include <cstddef>
#include <string_view>

namespace islang {
// Half-open byte offsets in the original source.
struct Span {
    std::size_t begin;
    std::size_t end;
};

struct Point {
    std::size_t line, column;
};

Point locate(std::string_view source, std::size_t offset);
} // namespace islang
