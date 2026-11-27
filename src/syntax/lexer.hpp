#pragma once
#include "diagnostics/result.hpp"
#include <vector>

namespace islang {
enum class TokenKind { end, word, digits, punctuation };

struct Token {
    TokenKind        kind;
    std::string_view text;
    SourceSpan       span;
};

// Token text borrows the source. The final token marks end of input.
Result<std::vector<Token>> lex(std::string_view source);
} // namespace islang
