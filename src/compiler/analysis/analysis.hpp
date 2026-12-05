#pragma once
#include <iosfwd>
#include <filesystem>
#include <map>
#include <memory>
#include <string_view>

namespace islang {
class Sources;

// Write a versioned report for editor integrations without executing the program.
void analyze(std::string_view source, std::ostream& output);
void analyze(const Sources& sources, std::ostream& output);

class AnalysisSession {
    struct State;
    std::unique_ptr<State> state;
public:
    AnalysisSession();
    ~AnalysisSession();
    void edit(std::string_view source, std::filesystem::path path,
              std::map<std::filesystem::path, std::string> overlays, std::ostream& output);
    void probe(std::string_view source, std::filesystem::path path,
               std::map<std::filesystem::path, std::string> overlays, std::ostream& output);
    void inspect(std::size_t snapshot, std::ostream& output);
};
} // namespace islang
