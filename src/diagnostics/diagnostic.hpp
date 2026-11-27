#pragma once

#include <cstddef>
#include <iosfwd>
#include <string>
#include <string_view>

namespace islang {
struct SourceSpan {
    std::size_t begin;
    std::size_t end;
};

enum class DiagnosticCode {
    invalid_utf8,
    invalid_character,
    expected_token,
    expected_name,
    unknown_name,
    unknown_member,
    invalid_literal,
    expected_type,
    invalid_initializer,
    duplicate_binding,
    invalid_operation,
    vm_error
};

struct Diagnostic {
    DiagnosticCode code;
    SourceSpan     span;
    std::string    message;
};

void render_diagnostic(const Diagnostic& diagnostic, std::string_view path, std::string_view source,
                       std::ostream& output);
} // namespace islang
