#include "diag.hpp"
#include "string/utf8.hpp"
#include <ostream>

namespace islang {
void render_diag(const Diag& diagnostic, std::string_view path, std::string_view source,
                 std::ostream& output) {
    auto [line, column] = locate(source, diagnostic.span.begin);
    output << path << ':' << line << ':' << column << ": ";
    if (diagnostic.severity == Severity::warning)
        output << "warning: ";
    if (diagnostic.severity == Severity::note)
        output << "note: ";
    output << diagnostic.message << '\n';
}
} // namespace islang
