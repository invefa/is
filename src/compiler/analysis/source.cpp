#include "source.hpp"
#include "json.hpp"
#include "compiler/source/sources.hpp"
#include "string/utf8.hpp"
#include <algorithm>
#include <type_traits>

namespace islang::analysis {
namespace {
void advance_position(std::string_view source, std::size_t stop, std::size_t& i, Point& point) {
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
} // namespace

SourceLocations::FilePositions::FilePositions(const SourceFile& file) : path(path_text(file.path)) {
    checkpoints.push_back({bom_width(file.text), {0, 0}});
}

Point SourceLocations::FilePositions::locate(std::string_view source, std::size_t offset) {
    constexpr std::size_t checkpoint_stride = 128;
    const auto stop = std::min(offset, source.size());
    // Extend only as far as needed. A checkpoint always ends on a character boundary.
    auto checkpoint = checkpoints.back();
    while (stop > checkpoint.offset && stop - checkpoint.offset >= checkpoint_stride) {
        const auto next = checkpoint.offset + checkpoint_stride;
        do {
            advance_position(source, source.size(), checkpoint.offset, checkpoint.position);
        } while (checkpoint.offset < next);
        checkpoints.push_back(checkpoint);
    }
    const auto next = std::ranges::upper_bound(checkpoints, stop, {}, &Checkpoint::offset);
    if (next == checkpoints.begin())
        return {0, 0};
    auto [i, point] = *std::prev(next);
    while (i < stop)
        advance_position(source, stop, i, point);
    return point;
}

void SourceLocations::write(std::ostream& out, Span span) {
    write(out, sources.containing(span), span);
}

void SourceLocations::write(std::ostream& out, const SourceFile& file, Span span) {
    span = {span.begin - file.origin, span.end - file.origin};
    out << "\"range\":";
    write_span(out, span);
    if (file.origin != 0) {
        auto& index = positions.try_emplace(file.origin, file).first->second;
        out << ",\"file\":";
        write_string(out, index.path);
        auto start = index.locate(file.text, span.begin);
        auto end   = index.locate(file.text, span.end);
        out << ",\"position\":[" << start.line << ',' << start.column << ','
            << end.line << ',' << end.column << ']';
    }
}

DefinitionBodies definition_bodies(const Sources& sources) {
    DefinitionBodies bodies;
    for (const auto& node : sources.parsent().nodes)
        if (node.body_start)
            bodies.emplace(std::pair{node.span.end, node.span.begin}, *node.body_start);
    return bodies;
}

void SourceLocations::write_definition(std::ostream& out, Span span, const DefinitionBodies& bodies) {
    const auto& file = sources.containing(span);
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
    write(out, file, span);
    out << ",\"text\":";
    write_string(out, source.substr(0, size));
    if (size < source.size())
        out << ",\"truncated\":true";

    auto body = bodies.lower_bound(std::pair{span.end, span.begin});
    if (body != bodies.end() && body->first.first == span.end && body->second < span.begin + size) {
        const auto cutoff = body->second - span.begin;
        auto preview = std::string(source.substr(0, cutoff));
        while (!preview.empty() && std::string_view(" \t\r\n").find(preview.back()) !=
                                    std::string_view::npos)
            preview.pop_back();
        preview += source[cutoff] == '{' ? " { … }" : " => …";
        out << ",\"preview\":";
        write_string(out, preview);
    }
    out << '}';
}

std::map<std::size_t, Span> binding_sources(const Sources& sources) {
    const auto& parsent = sources.parsent();
    std::map<std::size_t, Span> result;
    auto remember = [&](const parser::Name& name, Span definition) {
        result.emplace(name.span.begin, Span{std::min(name.span.begin, definition.begin),
                                             std::max(name.span.end, definition.end)});
    };
    auto declarations = [&](const parser::Scope& scope) {
        for (const auto& item : scope.statements) {
            if (auto decl = std::get_if<parser::Declaration>(&item); decl && decl->label)
                remember(*decl->label, parsent[decl->target].span);
        }
    };
    for (std::size_t i = 0; i < sources.file_count(); ++i)
        declarations(sources.file(i).root);
    for (const auto& node : parsent.nodes) {
        std::visit([&]<class T>(const T& item) {
            if constexpr (std::is_same_v<T, parser::Scope>) {
                declarations(item);
            } else if constexpr (std::is_same_v<T, parser::Struct> ||
                                 std::is_same_v<T, parser::Union> ||
                                 std::is_same_v<T, parser::Space> ||
                                 std::is_same_v<T, parser::ConstScope>) {
                declarations(item.body);
            } else if constexpr (std::is_same_v<T, parser::Form>) {
                if (auto block = std::get_if<parser::Scope>(&item.body))
                    declarations(*block);
                for (const auto& param : item.parameters)
                    remember(param.name, parsent[param.constraint].span);
            } else if constexpr (std::is_same_v<T, parser::Fn>) {
                for (const auto& param : item.parameters)
                    if (param.name)
                        remember(*param.name, parsent[param.type].span);
            } else if constexpr (std::is_same_v<T, parser::Enum>) {
                declarations(item.body);
            } else if constexpr (std::is_same_v<T, parser::Tuple>) {
                for (const auto& part : item.parts)
                    if (part.name)
                        remember(*part.name, parsent[part.operand].span);
            }
        }, node.as);
    }
    return result;
}
} // namespace islang::analysis
