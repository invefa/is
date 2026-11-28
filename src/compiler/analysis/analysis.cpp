#include "analysis.hpp"
#include "json.hpp"
#include "semantics.hpp"
#include "syntax.hpp"
#include "compiler/parser/parser.hpp"
#include "compiler/project/project.hpp"

namespace islang {
namespace {
void write_diagnostic(std::ostream& out, std::string_view stage, const Diag& diagnostic) {
    out << "{\"stage\":";
    analysis::write_string(out, stage);
    out << ",\"range\":";
    analysis::write_span(out, diagnostic.span);
    out << ",\"message\":";
    analysis::write_string(out, diagnostic.message);
    out << '}';
}
} // namespace

void analyze(std::string_view source, std::ostream& out) {
    out << "{\"version\":1,\"syntax\":";
    auto parsent = parse(source);
    if (!parsent) {
        out << "null,\"semantics\":null,\"diagnostics\":[";
        write_diagnostic(out, "parse", parsent.error());
        out << "]}\n";
        return;
    }

    analysis::write_syntax(out, *parsent, source.size());
    out << ",\"semantics\":";
    Occurrences occurrences;
    auto module = elaborate(*parsent, &occurrences);
    if (!module) {
        out << "null,\"diagnostics\":[";
        write_diagnostic(out, "elab", module.error());
        out << "]}\n";
        return;
    }

    analysis::write_semantics(out, *module, occurrences);
    out << ",\"diagnostics\":[";
    auto lir = project(module->entry, module->ctx, {source.size(), source.size()});
    if (!lir)
        write_diagnostic(out, "project", lir.error());
    out << "]}\n";
}
} // namespace islang
