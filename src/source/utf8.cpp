#include "utf8.hpp"
#include <algorithm>

namespace islang {
std::optional<Codepoint> decode_utf8(std::string_view bytes) {
    if (bytes.empty())
        return {};
    const auto lead = static_cast<unsigned char>(bytes.front());
    if (lead <= 0x7f)
        return Codepoint{lead, 1};
    if (lead < 0xc2 || lead > 0xf4)
        return {};
    const std::size_t width = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
    if (bytes.size() < width)
        return {};
    char32_t value = lead & (0x7f >> width);
    for (std::size_t i = 1; i < width; ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i]);
        if ((byte & 0xc0) != 0x80)
            return {};
        value = (value << 6) | (byte & 0x3f);
    }
    if ((width == 3 && value < 0x800) || (width == 4 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff)
        return {};
    return Codepoint{value, width};
}

std::size_t bom_width(std::string_view source) {
    return source.starts_with("\xef\xbb\xbf") ? 3 : 0;
}

SourcePoint locate(std::string_view source, std::size_t offset) {
    SourcePoint point{1, 1};
    const auto  end = std::min(offset, source.size());
    for (auto i = bom_width(source); i < end;) {
        if (source[i] == '\r' || source[i] == '\n') {
            if (source[i++] == '\r' && i < end && source[i] == '\n')
                ++i;
            ++point.line;
            point.column = 1;
        } else {
            auto cp  = decode_utf8(source.substr(i));
            i       += cp ? cp->width : 1;
            ++point.column;
        }
    }
    return point;
}
} // namespace islang
