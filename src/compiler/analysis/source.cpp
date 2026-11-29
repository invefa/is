#include "source.hpp"
#include "json.hpp"
#include "compiler/source/sources.hpp"
#include "string/utf8.hpp"
#include <algorithm>

namespace islang::analysis {
namespace {
Point editor_position(std::string_view source, std::size_t offset) {
    Point point{0, 0};
    auto stop = std::min(offset, source.size());
    for (std::size_t i = bom_width(source); i < stop;) {
        if (source[i] == '\r' || source[i] == '\n') {
            if (source[i++] == '\r' && i < stop && source[i] == '\n')
                ++i;
            ++point.line;
            point.column = 0;
        } else {
            auto cp = decode_utf8(source.substr(i));
            i += cp ? cp->width : 1;
            point.column += cp && cp->width == 4 ? 2 : 1;
        }
    }
    return point;
}
}

void write_location(std::ostream& out, const SourceFile& file, Span span) {
    span = {span.begin - file.origin, span.end - file.origin};
    out << "\"range\":";
    write_span(out, span);
    if (file.origin != 0) {
        out << ",\"file\":";
        write_string(out, path_text(file.path));
        auto start = editor_position(file.text, span.begin);
        auto end   = editor_position(file.text, span.end);
        out << ",\"position\":[" << start.line << ',' << start.column << ','
            << end.line << ',' << end.column << ']';
    }
}

void write_definition(std::ostream& out, const SourceFile& file, Span span) {
    constexpr std::size_t preview_bytes = 768;
    auto source = std::string_view(file.text).substr(span.begin - file.origin, span.end - span.begin);
    std::size_t size = 0;
    while (size < source.size() && size < preview_bytes) {
        auto cp = decode_utf8(source.substr(size));
        if (!cp)
            break;
        size += cp->width;
    }
    out << '{';
    write_location(out, file, span);
    out << ",\"text\":";
    write_string(out, source.substr(0, size));
    if (size < source.size())
        out << ",\"truncated\":true";
    out << '}';
}
} // namespace islang::analysis
