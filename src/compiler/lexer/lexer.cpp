#include "compiler/lexer/lexer.hpp"
#include "string/utf8.hpp"

namespace islang {
namespace {
bool digit(char32_t c) {
    return c >= U'0' && c <= U'9';
}

bool identifier_start(char32_t c) {
    return c == U'_' || (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') ||
           (c >= 0x4e00 && c <= 0x9fff) || (c >= 0x391 && c <= 0x3a9) ||
           (c >= 0x3b1 && c <= 0x3c9) || (c >= 0x410 && c <= 0x44f) || (c >= 0x2160 && c <= 0x2188);
}

bool blank(char32_t c) {
    return c == U' ' || (c >= U'\t' && c <= U'\r');
}

class Lexer {
    std::string_view         source;
    std::size_t              offset;
    std::optional<Codepoint> current;

    void advance() {
        offset  += current->width;
        current  = decode_utf8(source.substr(offset));
    }

    Status string_literal() {
        auto begin = offset;
        advance();
        while (current && current->value != U'\r' && current->value != U'\n') {
            if (current->value == U'"') {
                advance();
                return std::monostate{};
            }
            if (current->value == U'\\') {
                advance();
                if (!current || current->value == U'\r' || current->value == U'\n')
                    break;
            }
            advance();
        }
        if (!current && offset != source.size())
            return Diag{DiagId::invalid_utf8, {offset, offset + 1}, "invalid UTF-8 sequence"};
        return Diag{DiagId::invalid_literal, {begin, offset}, "unterminated string literal"};
    }

public:
    explicit Lexer(std::string_view input)
        : source(input), offset(bom_width(input)), current(decode_utf8(input.substr(offset))) {}

    Result<std::vector<Token>> scan() {
        std::vector<Token> tokens;
        while (current) {
            if (blank(current->value)) {
                advance();
                continue;
            }
            if (source.substr(offset).starts_with("//")) {
                do {
                    advance();
                } while (current && current->value != U'\r' && current->value != U'\n');
                continue;
            }
            auto      start = offset;
            TokenKind kind;
            if (identifier_start(current->value)) {
                kind = TokenKind::word;
                do {
                    advance();
                } while (current && (identifier_start(current->value) || digit(current->value)));
            } else if (current->value == U'"') {
                if (auto status = string_literal(); !status)
                    return status.error();
                kind = TokenKind::string;
            } else if (digit(current->value)) {
                kind = TokenKind::digits;
                do {
                    advance();
                } while (current && digit(current->value));
            } else {
                auto c = current->value;
                advance();
                if (c < 0x21 || c > 0x7e)
                    return Diag{DiagId::invalid_character,
                                {start, offset},
                                "unrecognized source character"};
                kind = TokenKind::punctuation;
                // Parse '>=' in context: '>' may close a form before an assignment.
                if (current && ((c == U':' && current->value == U':') ||
                                (c == U'=' && current->value == U'>') ||
                                ((c == U'=' || c == U'!' || c == U'<') &&
                                 current->value == U'=')))
                    advance();
            }
            tokens.push_back({kind, source.substr(start, offset - start), {start, offset}});
        }
        if (offset != source.size())
            return Diag{DiagId::invalid_utf8, {offset, offset + 1}, "invalid UTF-8 sequence"};
        tokens.push_back({TokenKind::end, {}, {offset, offset}});
        return tokens;
    }
};
} // namespace

Result<std::vector<Token>> lex(std::string_view source) {
    return Lexer(source).scan();
}
} // namespace islang
