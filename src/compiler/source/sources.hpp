#pragma once
#include "compiler/syntax/astnode.hpp"
#include "compiler/syntax/sugar.hpp"
#include "report/result.hpp"
#include <filesystem>
#include <map>
#include <set>

namespace islang {
struct SourceFile {
    std::filesystem::path   path;
    std::string             text;
    std::size_t             origin;
    parser::Scope           root;
    std::optional<Diag>     error;
    parser::FileControls   controls;

    bool is_module() const {
        if (controls.isprim)
            return *controls.isprim == parser::FileMode::module;
        return path.extension() == ".is" ||
               (path.extension() == ".isp" && text.starts_with("// isprim module"));
    }
};

struct ModuleImport {
    std::size_t file;
    std::size_t path_segments;
};

using SourceOverlays = std::map<std::filesystem::path, std::string>;

// Parser references and spans are unique within a compilation. Each file has
// its own byte interval, including its end-of-input position.
class Sources {
    parser::Parsent                             syntax;
    std::vector<SourceFile>                      files;
    std::map<std::filesystem::path, std::size_t>  by_path;
    std::map<parser::ParsentRef, Result<ModuleImport>> imports;
    std::set<std::size_t>                        loading;
    SourceOverlays                               overlays;
    std::vector<Diag>                             parse_errors;
    std::size_t                                   entry_nodes{};

    void parse_file(std::size_t index, bool recover);
    Result<ModuleImport> resolve(const SourceFile& from, const parser::AstNode& node);

public:
    Sources(std::string_view text, std::filesystem::path path = {}, bool recover = false,
            SourceOverlays overlays = {});

    const parser::Parsent& parsent() const { return syntax; }
    const SourceFile& entry() const { return files.front(); }
    const SourceFile& file(std::size_t id) const { return files[id]; }
    std::size_t file_count() const { return files.size(); }
    bool has_primitive_syntax() const;
    const std::vector<Diag>& diagnostics() const { return parse_errors; }
    std::size_t entry_node_count() const { return entry_nodes; }
    const Result<ModuleImport>* imported_file(parser::ParsentRef ref) const;
    const SourceFile& containing(Span span) const;
    void render(const Diag& diagnostic, std::ostream& output) const;
};

std::string path_text(const std::filesystem::path& path);
std::filesystem::path source_path(std::string_view utf8);
} // namespace islang
