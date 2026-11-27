#include "diagnostic.hpp"
#include "source/utf8.hpp"
#include <ostream>

namespace islang {
void render_diagnostic(const Diagnostic& diagnostic, std::string_view path, std::string_view source,
                       std::ostream& output) {
    auto [line, column] = locate(source, diagnostic.span.begin);
    output << path << ':' << line << ':' << column << ": " << diagnostic.message << '\n';
}
} // namespace islang
