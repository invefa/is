#pragma once
#include "compiler/parser/parser.hpp"
#include <list>

namespace islang {
// Cached files have local spans and node indices. Each analysis imports a
// relocated copy into its own arena, including the syntax it elaborates later.
class ParseCache {
    struct Entry {
        std::string text;
        bool recovery;
        bool restricted;
        parser::Parsent syntax;
        parser::FileControls controls;
        std::vector<Diag> diagnostics;
        std::optional<Diag> error;

        Entry(std::string_view source, bool recover, bool strict);
        std::size_t bytes() const;
    };
    std::list<Entry> entries;
    std::size_t occupied{};
public:
    Result<parser::Scope> parse(std::string_view text, std::size_t origin, parser::Parsent& parsent,
                                std::vector<Diag>* diagnostics, parser::FileControls& controls);
};
} // namespace islang
