#include "sources.hpp"
#include "compiler/parser/parser.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>

namespace islang {
namespace fs = std::filesystem;

std::string path_text(const fs::path& path) {
    auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path source_path(std::string_view utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

Sources::Sources(std::string_view text, fs::path path, bool recover) {
    if (!path.empty()) {
        std::error_code error;
        auto canonical = fs::weakly_canonical(path, error);
        if (!error)
            path = std::move(canonical);
        by_path.emplace(path, 0);
    }
    files.push_back({std::move(path), std::string(text), 0});
    parse_file(0, recover);
    syntax.root = files.front().root;
}

void Sources::parse_file(std::size_t index, bool recover) {
    auto& file = files[index];
    auto root = parse_into(file.text, file.origin, syntax, recover ? &parse_errors : nullptr);
    if (!root) {
        file.error = root.error();
        return;
    }
    file.root = std::move(root).value();
    if (index == 0)
        entry_nodes = syntax.nodes.size();

    std::vector<parser::ParsentRef> declarations;
    for (const auto& item : file.root.statements) {
        auto declaration = std::get_if<parser::Declaration>(&item);
        if (declaration && std::holds_alternative<parser::Mod>(syntax[declaration->target].as))
            declarations.push_back(declaration->target);
    }
    loading.insert(index);
    for (auto ref : declarations) {
        auto imported = resolve(files[index], syntax[ref]);
        imports.emplace(ref, std::move(imported));
    }
    loading.erase(index);
}

Result<std::size_t> Sources::resolve(const SourceFile& from, const parser::AstNode& node) {
    const auto span = node.span;
    const auto& module = std::get<parser::Mod>(node.as);
    if (from.path.empty())
        return Diag{DiagId::invalid_module, span, "mod requires a source file path"};

    const auto spelling = module.path.value_or(module.name.text + ".is");
    if (spelling.find('\0') != std::string::npos)
        return Diag{DiagId::invalid_module, span, "invalid module path"};
    const auto relative = source_path(spelling);
    if (relative.has_root_path() || relative.extension() != ".is")
        return Diag{DiagId::invalid_module, span, "expected a relative .is module path"};

    std::error_code error;
    const auto path = fs::canonical(from.path.parent_path() / relative, error);
    if (error || !fs::is_regular_file(path, error))
        return Diag{DiagId::invalid_module, span, "cannot open module '" + spelling + "'"};
    if (auto existing = by_path.find(path); existing != by_path.end()) {
        if (loading.contains(existing->second))
            return Diag{DiagId::invalid_module, span, "cyclic module dependency on '" +
                                                   path_text(path) + "'"};
        return existing->second;
    }

    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return Diag{DiagId::invalid_module, span, "cannot open module '" + spelling + "'"};
    std::ostringstream text;
    text << stream.rdbuf();
    if (stream.bad() || text.bad())
        return Diag{DiagId::invalid_module, span, "cannot read module '" + spelling + "'"};

    const auto index = files.size();
    const auto origin = files.back().origin + files.back().text.size() + 1;
    by_path.emplace(path, index);
    files.push_back({path, text.str(), origin});
    parse_file(index, false);
    return index;
}

const Result<std::size_t>* Sources::imported_file(parser::ParsentRef ref) const {
    auto imported = imports.find(ref);
    return imported == imports.end() ? nullptr : &imported->second;
}

const SourceFile& Sources::containing(Span span) const {
    auto after = std::upper_bound(files.begin(), files.end(), span.begin,
        [](std::size_t position, const SourceFile& file) { return position < file.origin; });
    return *std::prev(after);
}

void Sources::render(const Diag& diagnostic, std::ostream& out) const {
    const auto& file = containing(diagnostic.span);
    auto local = diagnostic;
    local.span = {diagnostic.span.begin - file.origin, diagnostic.span.end - file.origin};
    render_diag(local, file.path.empty() ? "-" : path_text(file.path), file.text, out);
}
} // namespace islang
