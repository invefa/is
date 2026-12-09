#include "analysis.hpp"
#include "json.hpp"
#include "semantics.hpp"
#include "source.hpp"
#include "syntax.hpp"
#include "compiler/check.hpp"
#include "compiler/project/project.hpp"
#include "compiler/source/sources.hpp"
#include "compiler/source/parse_cache.hpp"
#include <set>
#include <sstream>
#include <tuple>

namespace islang {
namespace {
void write_diagnostic(std::ostream& out, analysis::SourceLocations& locations,
                      std::string_view stage, const Diag& diagnostic) {
    out << "{\"stage\":";
    analysis::write_string(out, stage);
    out << ',';
    locations.write(out, diagnostic.span);
    out << ",\"message\":";
    analysis::write_string(out, diagnostic.message);
    if (diagnostic.severity == Severity::warning)
        out << ",\"severity\":\"warning\"";
    if (diagnostic.severity == Severity::note)
        out << ",\"severity\":\"note\"";
    if (!diagnostic.notes.empty()) {
        out << ",\"notes\":[";
        bool first = true;
        for (const auto& note : diagnostic.notes) {
            if (!first)
                out << ',';
            first = false;
            out << '{';
            locations.write(out, note.span);
            out << ",\"message\":";
            analysis::write_string(out, note.message);
            out << '}';
        }
        out << ']';
    }
    out << '}';
}
std::string diagnostics_for(const Sources& sources, const CheckedModule& checked) {
    const auto& entry = sources.entry();
    analysis::SourceLocations locations(sources);
    std::ostringstream out;
    out << '[';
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
        write_diagnostic(out, locations, stage, diagnostic);
    };
    for (const auto& diagnostic : checked.parse_errors)
        emit("parse", diagnostic);
    for (const auto& diagnostic : checked.semantic_errors) {
        // A recovered selector already has a parser diagnostic at the missing operand.
        if (diagnostic.code == DiagId::expected_name && diagnostic.span.begin == diagnostic.span.end)
            continue;
        const auto& file = sources.containing(diagnostic.span);
        auto stage = file.error ? "parse" :
                     diagnostic.code == DiagId::invalid_module ? "module" : "elab";
        emit(stage, diagnostic);
    }
    if (first && checked.module) {
        const auto& module = checked.module;
        auto end = entry.text.size();
        std::vector<Diag> warnings;
        auto projection = check_projection(module->entry, module->ctx, {end, end}, module->native_exports, &warnings);
        if (!projection)
            emit("project", projection.error());
        for (const auto& warning : warnings)
            emit("project", warning);
    }
    for (const auto& warning : checked.warnings)
        emit("elab", warning);
    out << ']';
    return std::move(out).str();
}

void write_report(const Sources& sources, CheckedModule& checked, std::string_view diagnostics,
                  std::ostream& out, bool editor = false, std::size_t revision = 0) {
    out << "{\"version\":4";
    if (editor)
        out << ",\"editor\":true,\"snapshot\":" << revision;
    out << ",\"dependencies\":[";
    for (std::size_t i = 1; i < sources.file_count(); ++i) {
        if (i != 1)
            out << ',';
        analysis::write_string(out, path_text(sources.file(i).path));
    }
    out << "],\"syntax\":";
    const auto& module = checked.module;
    if (sources.entry().error)
        out << "null";
    else
        analysis::write_syntax(out, module ? *module->syntax : sources.parsent(),
                               sources.entry().text.size(), *checked.trace);
    out << ",\"semantics\":";
    if (module)
        analysis::write_semantics(out, *module, *checked.trace, sources, editor);
    else
        out << "null";
    out << ",\"diagnostics\":" << diagnostics << "}\n";
}
} // namespace

void analyze(std::string_view source, std::ostream& out) {
    analyze(Sources(source, {}, true), out);
}

void analyze(const Sources& sources, std::ostream& out) {
    auto checked = check_module(sources, {CheckMode::recovery, true, true});
    write_report(sources, checked, diagnostics_for(sources, checked), out);
}

struct AnalysisSession::State {
    struct Snapshot {
        Sources sources;
        CheckedModule checked;
        std::string diagnostics;
        Snapshot(std::string_view source, std::filesystem::path path, SourceOverlays overlays, ParseCache& cache)
            : sources(source, std::move(path), true, std::move(overlays), &cache),
              checked(check_module(sources, {CheckMode::recovery, true, true})),
              diagnostics(diagnostics_for(sources, checked)) {}
    };
    ParseCache cache;
    std::unique_ptr<Snapshot> current;
    std::size_t revision{};
};

AnalysisSession::AnalysisSession() : state(std::make_unique<State>()) {}
AnalysisSession::~AnalysisSession() = default;

void AnalysisSession::edit(std::string_view source, std::filesystem::path path,
                           SourceOverlays overlays, std::ostream& output) {
    state->current.reset();
    state->current = std::make_unique<State::Snapshot>(source, std::move(path), std::move(overlays), state->cache);
    auto& shot = *state->current;
    write_report(shot.sources, shot.checked, shot.diagnostics, output, true, ++state->revision);
}

void AnalysisSession::probe(std::string_view source, std::filesystem::path path,
                             SourceOverlays overlays, std::ostream& output) {
    State::Snapshot shot(source, std::move(path), std::move(overlays), state->cache);
    write_report(shot.sources, shot.checked, shot.diagnostics, output);
}

void AnalysisSession::inspect(std::size_t snapshot, std::ostream& output) {
    if (!state->current || snapshot != state->revision) {
        output << "null\n";
        return;
    }
    auto& shot = *state->current;
    write_report(shot.sources, shot.checked, shot.diagnostics, output);
}
} // namespace islang
