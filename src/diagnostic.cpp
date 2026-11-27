#include "diagnostic.hpp"
#include <algorithm>
#include <ostream>

namespace islang {
void render_diagnostic(const Diagnostic& diagnostic, std::string_view path,
                       std::string_view source, std::ostream& output) {
    auto prefix = source.substr(0, diagnostic.span.begin);
    auto line = 1 + std::count(prefix.begin(), prefix.end(), '\n');
    auto newline = prefix.rfind('\n');
    auto column = newline == prefix.npos ? prefix.size() + 1 : prefix.size() - newline;
    output << path << ':' << line << ':' << column << ": " << diagnostic.message << '\n';
}
}
