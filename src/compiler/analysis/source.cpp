#include "source.hpp"
#include "json.hpp"
#include "compiler/source/sources.hpp"
#include "string/utf8.hpp"
#include <algorithm>
#include <type_traits>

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

DefinitionBodies definition_bodies(const Sources& sources) {
    DefinitionBodies bodies;
    for (const auto& node : sources.parsent().nodes)
        if (node.body_start)
            bodies.emplace(std::pair{node.span.end, node.span.begin}, *node.body_start);
    return bodies;
}

void write_definition(std::ostream& out, const SourceFile& file, Span span,
                      const DefinitionBodies& bodies) {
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
                for (const auto& variant : item.variants)
                    remember(variant.name,
                             variant.payload ? parsent[*variant.payload].span : variant.name.span);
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
