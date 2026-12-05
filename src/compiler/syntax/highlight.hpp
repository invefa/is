#pragma once
#include <array>
#include <optional>
#include <string_view>

namespace islang {
enum class Highlight { keyword, type, function, variant, operation };

inline constexpr std::array<std::string_view, 5> highlight_names = {
    "keyword", "type", "function", "variant", "operator",
};

constexpr std::string_view highlight_spelling(Highlight kind) {
    return highlight_names[static_cast<std::size_t>(kind)];
}

constexpr std::optional<Highlight> parse_highlight(std::string_view spelling) {
    for (std::size_t i = 0; i < highlight_names.size(); ++i)
        if (highlight_names[i] == spelling)
            return static_cast<Highlight>(i);
    return {};
}
} // namespace islang
