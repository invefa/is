#pragma once
#include "compiler/lexer/location.hpp"
#include <ostream>

namespace islang::analysis {
inline void write_string(std::ostream& out, std::string_view value) {
    constexpr std::string_view hex = "0123456789abcdef";
    out << '"';
    for (unsigned char c : value) {
        if (c == '"' || c == '\\')
            out << '\\' << static_cast<char>(c);
        else if (c < 0x20)
            out << "\\u00" << hex[c >> 4] << hex[c & 15];
        else
            out << static_cast<char>(c);
    }
    out << '"';
}

inline void write_span(std::ostream& out, Span span) {
    out << '[' << span.begin << ',' << span.end << ']';
}

template <class Range, class WriteItem>
void write_array(std::ostream& out, const Range& range, WriteItem write_item) {
    out << '[';
    bool first = true;
    for (const auto& item : range) {
        if (!first)
            out << ',';
        first = false;
        write_item(item);
    }
    out << ']';
}
} // namespace islang::analysis
