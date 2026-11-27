#pragma once

#include "diagnostics/diagnostic.hpp"
#include <string_view>

namespace islang {
enum class TokenKind { end, word, digits, punctuation };
struct Token {
    TokenKind kind;
    std::string_view text;
    SourceSpan span;
};

class Lexer {
    std::string_view source;
    std::size_t cursor{};
public:
    explicit Lexer(std::string_view input) : source(input) {}
    Token next();
};
}
