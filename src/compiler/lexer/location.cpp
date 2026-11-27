#include "location.hpp"
#include "string/utf8.hpp"

namespace islang {
Point locate(std::string_view source, std::size_t offset) {
    Point      point{1, 1};
    const auto end = std::min(offset, source.size());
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
