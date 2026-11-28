#include "analysis.hpp"
#include "json.hpp"
#include "semantics.hpp"
#include "syntax.hpp"
#include "compiler/project/project.hpp"
#include "compiler/source/sources.hpp"
#include "string/utf8.hpp"
#include <algorithm>

namespace islang {
namespace {
Point editor_position(std::string_view source, std::size_t offset) {
    Point point{0, 0};
    for (std::size_t i = bom_width(source); i < std::min(offset, source.size());) {
        if (source[i] == '\r' || source[i] == '\n') {
            if (source[i++] == '\r' && i < offset && i < source.size() && source[i] == '\n')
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

void write_diagnostic(std::ostream& out, const Sources& sources, std::string_view stage,
                      const Diag& diagnostic) {
    const auto& file = sources.containing(diagnostic.span);
    auto span = Span{diagnostic.span.begin - file.origin, diagnostic.span.end - file.origin};
    out << "{\"stage\":";
    analysis::write_string(out, stage);
    out << ",\"range\":";
    analysis::write_span(out, span);
    if (file.origin != 0) {
        out << ",\"file\":";
        analysis::write_string(out, path_text(file.path));
        auto start = editor_position(file.text, span.begin);
        auto end = editor_position(file.text, span.end);
        out << ",\"position\":[" << start.line << ',' << start.column << ','
            << end.line << ',' << end.column << ']';
    }
    out << ",\"message\":";
    analysis::write_string(out, diagnostic.message);
    out << '}';
}
} // namespace

void analyze(std::string_view source, std::ostream& out) {
    analyze(Sources(source, {}, true), out);
}

void analyze(const Sources& sources, std::ostream& out) {
    const auto& entry = sources.entry();
    const auto& parsent = sources.parsent();
    out << "{\"version\":1,\"syntax\":";
    if (entry.error) {
        out << "null,\"semantics\":null,\"diagnostics\":[";
        write_diagnostic(out, sources, "parse", *entry.error);
        out << "]}\n";
        return;
    }

    analysis::write_syntax(out, parsent, entry.text.size(), sources.entry_node_count());
    out << ",\"semantics\":";
    Occurrences occurrences;
    std::vector<Diag> elab_errors;
    auto module = elaborate(parsent, &occurrences, &sources, &elab_errors);
    if (module) {
        std::erase_if(occurrences, [&](const Occurrence& item) {
            return item.range.end > entry.text.size();
        });
        analysis::write_semantics(out, *module, occurrences);
    } else {
        out << "null";
        elab_errors.push_back(module.error());
    }
    out << ",\"diagnostics\":[";
    bool first = true;
    auto emit = [&](std::string_view stage, const Diag& diagnostic) {
        if (!first)
            out << ',';
        first = false;
        write_diagnostic(out, sources, stage, diagnostic);
    };
    for (const auto& diagnostic : sources.diagnostics())
        emit("parse", diagnostic);
    for (const auto& diagnostic : elab_errors) {
        const auto& file = sources.containing(diagnostic.span);
        auto stage = file.error ? "parse" :
                     diagnostic.code == DiagId::invalid_module ? "module" : "elab";
        emit(stage, diagnostic);
    }
    if (first) {
        auto end = entry.text.size();
        auto lir = project(module->entry, module->ctx, {end, end});
        if (!lir)
            emit("project", lir.error());
    }
    out << "]}\n";
}
} // namespace islang
