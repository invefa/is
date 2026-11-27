#pragma once
#include <cstddef>
#include <optional>
#include <string_view>

namespace islang {
struct Codepoint {
    char32_t    value;
    std::size_t width;
};

std::optional<Codepoint> decode_utf8(std::string_view bytes);
std::size_t              bom_width(std::string_view source);

struct SourcePoint {
    std::size_t line, column;
};

SourcePoint locate(std::string_view source, std::size_t offset);
} // namespace islang
