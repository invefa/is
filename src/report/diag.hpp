#pragma once

#include "compiler/lexer/location.hpp"
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace islang {
enum class DiagId {
    invalid_utf8,
    invalid_character,
    unterminated_comment,
    expected_token,
    expected_name,
    unknown_name,
    unknown_member,
    invalid_literal,
    expected_type,
    invalid_initializer,
    duplicate_binding,
    invalid_module,
    invalid_operation,
    no_applicable_overload,
    runtime_dependency,
    closure_capture_cycle,
    vm_error
};

enum class Severity { error, warning, note };

struct DiagNote {
    Span        span;
    std::string message;
};

struct Diag {
    DiagId      code;
    Span        span;
    std::string message;
    Severity    severity{Severity::error};
    std::vector<DiagNote> notes{};
};

void render_diag(const Diag& diagnostic, std::string_view path, std::string_view source,
                 std::ostream& output);
} // namespace islang
