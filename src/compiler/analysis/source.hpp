#pragma once
#include "compiler/lexer/location.hpp"
#include <iosfwd>
#include <map>
#include <string>
#include <vector>

namespace islang {
struct SourceFile;
class Sources;

namespace analysis {
using DefinitionBodies = std::map<std::pair<std::size_t, std::size_t>, std::size_t>;
DefinitionBodies definition_bodies(const Sources& sources);

class SourceLocations {
    struct FilePositions {
        struct Checkpoint {
            std::size_t offset;
            Point position;
        };
        std::string path;
        std::vector<Checkpoint> checkpoints;

        explicit FilePositions(const SourceFile& file);
        Point locate(std::string_view source, std::size_t offset);
    };
    const Sources& sources;
    std::map<std::size_t, FilePositions> positions;

    void write(std::ostream& out, const SourceFile& file, Span span);
public:
    explicit SourceLocations(const Sources& sources) : sources(sources) {}
    void write(std::ostream& out, Span span);
    void write_definition(std::ostream& out, Span span, const DefinitionBodies& bodies);
};
std::map<std::size_t, Span> binding_sources(const Sources& sources);
}
}
