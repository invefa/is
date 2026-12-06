#pragma once
#include "compiler/syntax/astnode.hpp"
#include "compiler/syntax/sugar.hpp"
#include "report/result.hpp"
#include <deque>
#include <filesystem>
#include <memory>
#include <map>
#include <set>

namespace islang {
class ParseCache;
struct SourceFile {
    std::filesystem::path   path;
    std::string             text;
    std::size_t             origin;
    parser::Scope           root;
    std::optional<Diag>     error;
    parser::FileControls   controls;
    std::size_t            first_node{};
    std::size_t            end_node{};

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

inline constexpr std::size_t default_comptime_loop_limit = 10000;

using SourceOverlays = std::map<std::filesystem::path, std::string>;

// Parser references and spans are unique within a compilation. Each file has
// its own byte interval, including its end-of-input position.
class Sources {
    std::shared_ptr<parser::Parsent>             syntax = std::make_shared<parser::Parsent>();
    // Imports may appear while a lexical argument is parsed by elab.
    mutable std::deque<SourceFile>               files;
    mutable std::map<std::filesystem::path, std::size_t> by_path;
    mutable std::map<parser::ParsentRef, Result<ModuleImport>> imports;
    mutable std::set<std::size_t>                loading;
    SourceOverlays                               overlays;
    ParseCache*                                 parse_cache;
    std::size_t                                 loop_limit;
    mutable std::vector<Diag>                    parse_errors;

    void parse_file(std::size_t index, bool recover) const;
    Result<ModuleImport> resolve(const SourceFile& from, const parser::AstNode& node) const;

public:
    Sources(std::string_view text, std::filesystem::path path = {}, bool recover = false,
            SourceOverlays overlays = {}, ParseCache* parse_cache = nullptr,
            std::size_t loop_limit = default_comptime_loop_limit);
    Sources(const Sources&) = delete;
    Sources& operator=(const Sources&) = delete;

    const parser::Parsent& parsent() const { return *syntax; }
    std::shared_ptr<parser::Parsent> syntax_for_elaboration() const { return syntax; }
    const SourceFile& entry() const { return files.front(); }
    const SourceFile& file(std::size_t id) const { return files[id]; }
    std::size_t file_count() const { return files.size(); }
    std::size_t comptime_loop_limit() const { return loop_limit; }
    bool has_primitive_syntax() const;
    const std::vector<Diag>& diagnostics() const { return parse_errors; }
    std::size_t entry_node_count() const { return entry().end_node; }
    Result<ModuleImport> resolve_import(parser::ParsentRef ref) const;
    const SourceFile& containing(Span span) const;
    void render(const Diag& diagnostic, std::ostream& output) const;
};

std::string path_text(const std::filesystem::path& path);
std::filesystem::path source_path(std::string_view utf8);
} // namespace islang
