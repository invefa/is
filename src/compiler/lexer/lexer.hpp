#pragma once
#include "report/result.hpp"
#include <vector>

namespace islang {
enum class TokenKind { end, word, digits, real, string, character, punctuation, invalid };

struct Token {
    TokenKind        kind;
    std::string_view text;
    Span             span;
    std::size_t      line{};
};

// Token text borrows the source. The final token marks end of input.
Result<std::vector<Token>> lex(std::string_view source, std::vector<Diag>* diagnostics = nullptr);
} // namespace islang
