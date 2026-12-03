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

Sources::Sources(std::string_view text, fs::path path, bool recover, SourceOverlays snapshots) {
    for (auto& [name, content] : snapshots) {
        std::error_code error;
        auto canonical = fs::weakly_canonical(name, error);
        if (!error)
            overlays.insert_or_assign(std::move(canonical), std::move(content));
    }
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
    auto first_node = syntax.nodes.size();
    file.controls.restricted = file.path.extension() == ".isp";
    auto root = parse_into(file.text, file.origin, syntax, recover ? &parse_errors : nullptr,
                           &file.controls);
    if (!root) {
        file.error = root.error();
        return;
    }
    file.root = std::move(root).value();
    if (index == 0)
        entry_nodes = syntax.nodes.size();

    std::vector<parser::ParsentRef> declarations;
    for (auto i = first_node; i < syntax.nodes.size(); ++i)
        if (std::holds_alternative<parser::Mod>(syntax.nodes[i].as))
            declarations.push_back(parser::ParsentRef{i});
    loading.insert(index);
    for (auto ref : declarations) {
        auto imported = resolve(files[index], syntax[ref]);
        imports.emplace(ref, std::move(imported));
    }
    loading.erase(index);
}

Result<ModuleImport> Sources::resolve(const SourceFile& from, const parser::AstNode& node) {
    const auto span = node.span;
    const auto& module = std::get<parser::Mod>(node.as);
    if (from.path.empty())
        return Diag{DiagId::invalid_module, span, "mod requires a source file path"};

    auto path_for = [&](std::size_t segments) {
        if (module.string_path)
            return *module.string_path;
        std::string path;
        for (std::size_t i = 0; i < segments; ++i) {
            if (i != 0)
                path += '/';
            path += module.path[i].text;
        }
        return path + ".is";
    };
    auto candidate = [&](std::string_view spelling) -> Result<fs::path> {
        if (spelling.find('\0') != std::string::npos)
            return Diag{DiagId::invalid_module, span, "invalid module path"};
        auto relative = source_path(spelling);
        if (!relative.has_extension())
            relative += ".is";
        if (relative.has_root_path() || relative.extension() != ".is")
            return Diag{DiagId::invalid_module, span, "expected a relative .is module path"};

        std::error_code error;
        auto path = fs::weakly_canonical(from.path.parent_path() / relative, error);
        if (error || (!overlays.contains(path) && !fs::is_regular_file(path, error)))
            return fs::path{};
        return path;
    };

    auto segments = module.path.size();
    const auto requested = path_for(segments);
    auto path_result = candidate(requested);
    while (path_result && path_result->empty() && segments > 1)
        path_result = candidate(path_for(--segments));
    if (!path_result)
        return path_result.error();
    const auto& path = *path_result;
    if (path.empty())
        return Diag{DiagId::invalid_module, span, "cannot open module '" + requested + "'"};
    if (auto existing = by_path.find(path); existing != by_path.end()) {
        if (loading.contains(existing->second))
            return Diag{DiagId::invalid_module, span, "cyclic module dependency on '" +
                                                   path_text(path) + "'"};
        return ModuleImport{existing->second, segments};
    }

    std::string text;
    if (auto source = overlays.find(path); source != overlays.end()) {
        text = source->second;
    } else {
        std::ifstream stream(path, std::ios::binary);
        if (!stream)
            return Diag{DiagId::invalid_module, span, "cannot open module '" + requested + "'"};
        std::ostringstream contents;
        contents << stream.rdbuf();
        if (stream.bad() || contents.bad())
            return Diag{DiagId::invalid_module, span, "cannot read module '" + requested + "'"};
        text = std::move(contents).str();
    }

    const auto index = files.size();
    const auto origin = files.back().origin + files.back().text.size() + 1;
    by_path.emplace(path, index);
    files.push_back({path, std::move(text), origin});
    parse_file(index, false);
    return ModuleImport{index, segments};
}

const Result<ModuleImport>* Sources::imported_file(parser::ParsentRef ref) const {
    auto imported = imports.find(ref);
    return imported == imports.end() ? nullptr : &imported->second;
}

bool Sources::has_primitive_syntax() const {
    return std::ranges::any_of(files, [](const SourceFile& file) { return file.controls.restricted; });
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
    for (const auto& note : diagnostic.notes) {
        const auto& origin = containing(note.span);
        const auto position = Span{note.span.begin - origin.origin, note.span.end - origin.origin};
        render_diag({diagnostic.code, position, "note: " + note.message},
                    origin.path.empty() ? "-" : path_text(origin.path), origin.text, out);
    }
}
} // namespace islang
