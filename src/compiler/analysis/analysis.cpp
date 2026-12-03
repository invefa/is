#include "analysis.hpp"
#include "json.hpp"
#include "semantics.hpp"
#include "source.hpp"
#include "syntax.hpp"
#include "compiler/project/project.hpp"
#include "compiler/isprim/isprim.hpp"
#include "compiler/source/sources.hpp"
#include <set>
#include <tuple>

namespace islang {
namespace {
void write_diagnostic(std::ostream& out, const Sources& sources, std::string_view stage,
                      const Diag& diagnostic) {
    const auto& file = sources.containing(diagnostic.span);
    out << "{\"stage\":";
    analysis::write_string(out, stage);
    out << ',';
    analysis::write_location(out, file, diagnostic.span);
    out << ",\"message\":";
    analysis::write_string(out, diagnostic.message);
    if (diagnostic.severity == Severity::warning)
        out << ",\"severity\":\"warning\"";
    if (!diagnostic.notes.empty()) {
        out << ",\"notes\":[";
        bool first = true;
        for (const auto& note : diagnostic.notes) {
            if (!first)
                out << ',';
            first = false;
            out << '{';
            analysis::write_location(out, sources.containing(note.span), note.span);
            out << ",\"message\":";
            analysis::write_string(out, note.message);
            out << '}';
        }
        out << ']';
    }
    out << '}';
}
} // namespace

void analyze(std::string_view source, std::ostream& out) {
    analyze(Sources(source, {}, true), out);
}

void analyze(const Sources& sources, std::ostream& out) {
    const auto& entry = sources.entry();
    const auto& parsent = sources.parsent();
    out << "{\"version\":4,\"dependencies\":[";
    for (std::size_t i = 1; i < sources.file_count(); ++i) {
        if (i != 1)
            out << ',';
        analysis::write_string(out, path_text(sources.file(i).path));
    }
    out << "],\"syntax\":";
    if (entry.error) {
        out << "null,\"semantics\":null,\"diagnostics\":[";
        write_diagnostic(out, sources, "parse", *entry.error);
        out << "]}\n";
        return;
    }

    SemanticTrace trace;
    std::vector<Diag> elab_errors;
    std::vector<Diag> warnings;
    auto module = elaborate(parsent, &trace, &sources, &elab_errors, &warnings);
    analysis::write_syntax(out, parsent, entry.text.size(), sources.entry_node_count(), trace);
    out << ",\"semantics\":";
    if (module) {
        analysis::write_semantics(out, *module, trace, sources);
        if (sources.has_primitive_syntax()) {
            const parser::Isprim primitive(parsent, &module->ctx, &trace);
            for (auto& error : primitive.check_sugars(sources))
                elab_errors.push_back(std::move(error));
        }
    } else {
        out << "null";
        elab_errors.push_back(module.error());
    }
    out << ",\"diagnostics\":[";
    bool first = true;
    std::set<std::tuple<std::string_view, DiagId, Severity, std::size_t, std::size_t, std::string>> emitted;
    auto emit = [&](std::string_view stage, const Diag& diagnostic) {
        if (!emitted.emplace(stage, diagnostic.code, diagnostic.severity, diagnostic.span.begin,
                             diagnostic.span.end,
                             diagnostic.message).second)
            return;
        if (!first)
            out << ',';
        first = false;
        write_diagnostic(out, sources, stage, diagnostic);
    };
    for (const auto& diagnostic : sources.diagnostics())
        emit("parse", diagnostic);
    for (const auto& diagnostic : elab_errors) {
        // A recovered selector already has a parser diagnostic at the missing operand.
        if (diagnostic.code == DiagId::expected_name && diagnostic.span.begin == diagnostic.span.end)
            continue;
        const auto& file = sources.containing(diagnostic.span);
        auto stage = file.error ? "parse" :
                     diagnostic.code == DiagId::invalid_module ? "module" : "elab";
        emit(stage, diagnostic);
    }
    if (first && module) {
        auto end = entry.text.size();
        auto lir = project(module->entry, module->ctx, {end, end}, module->native_exports);
        if (!lir)
            emit("project", lir.error());
    }
    for (const auto& warning : warnings)
        emit("elab", warning);
    out << "]}\n";
}
} // namespace islang
