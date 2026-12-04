#include "compiler/lexer/lexer.hpp"
#include "base/value.hpp"
#include "string/identifier.hpp"
#include "string/utf8.hpp"

namespace islang {
namespace {
bool digit(char32_t c) {
    return c >= U'0' && c <= U'9';
}

bool blank(char32_t c) {
    return c == U' ' || (c >= U'\t' && c <= U'\r');
}

class Lexer {
    std::string_view         source;
    std::size_t              offset;
    std::size_t              line{};
    std::optional<Codepoint> current;

    void advance() {
        if (current->value == U'\n' ||
            (current->value == U'\r' && source.substr(offset, 2) != "\r\n"))
            ++line;
        offset  += current->width;
        current  = decode_utf8(source.substr(offset));
    }

    Diag invalid_utf8() const {
        return {DiagId::invalid_utf8, {offset, offset + 1}, "invalid UTF-8 sequence"};
    }

    Status block_comment() {
        const auto begin = offset;
        advance();
        advance();
        while (current) {
            if (source.substr(offset).starts_with("*/")) {
                advance();
                advance();
                return std::monostate{};
            }
            advance();
        }
        if (offset != source.size())
            return invalid_utf8();
        return Diag{DiagId::unterminated_comment, {begin, begin + 2},
                    "unterminated block comment"};
    }

    Status quoted_literal(char32_t quote) {
        auto begin = offset;
        advance();
        while (current && current->value != U'\r' && current->value != U'\n') {
            if (current->value == quote) {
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
            return invalid_utf8();
        return Diag{DiagId::invalid_literal, {begin, offset}, quote == U'\'' ? "unterminated character literal" : "unterminated string literal"};
    }

    void decimal_digits(std::optional<Span>& invalid_separator) {
        const auto begin = offset;
        while (current && (digit(current->value) || current->value == U'_')) {
            if (current->value == U'_' && !invalid_separator &&
                (offset == begin || !digit(source[offset - 1]) ||
                 offset + 1 == source.size() || !digit(source[offset + 1]))) {
                invalid_separator = Span{offset, offset + 1};
            }
            advance();
        }
    }

    Result<TokenKind> radix_number(unsigned radix) {
        const auto begin = offset;
        advance();
        advance();
        auto valid_digit = [radix](char32_t c) {
            if (digit(c))
                return c - U'0' < radix;
            return radix == 16 && ((c >= U'a' && c <= U'f') || (c >= U'A' && c <= U'F'));
        };
        const auto digits = offset;
        std::optional<Span> separator;
        while (current && (valid_digit(current->value) || current->value == U'_')) {
            if (current->value == U'_' && !separator &&
                (offset == digits || offset + 1 >= source.size() ||
                 !valid_digit(source[offset - 1]) || !valid_digit(source[offset + 1])))
                separator = Span{offset, offset + 1};
            advance();
        }
        if (current && identifier_continue(current->value)) {
            auto suffix_end = offset;
            while (auto c = decode_utf8(source.substr(suffix_end))) {
                if (!identifier_continue(c->value))
                    break;
                suffix_end += c->width;
            }
            auto suffix = source.substr(offset, suffix_end - offset);
            bool integer_suffix = false;
            for (auto type : numeric_types)
                integer_suffix |= is_integer(type) && number_name(type) == suffix;
            if (!integer_suffix) {
                while (offset < suffix_end)
                    advance();
                return Diag{DiagId::invalid_literal, {begin, offset},
                            "invalid digit or suffix in base-" + std::to_string(radix) + " integer literal"};
            }
        }
        if (offset == digits)
            return Diag{DiagId::invalid_literal, {begin, offset}, "expected digits after radix prefix"};
        if (separator)
            return Diag{DiagId::invalid_literal, *separator,
                        "numeric separator '_' must be between digits of the same radix"};
        return TokenKind::digits;
    }

    Result<TokenKind> number(bool after_dot) {
        if (const auto radix = integer_radix(source.substr(offset)); radix != 10)
            return radix_number(static_cast<unsigned>(radix));
        std::optional<Span> invalid_separator;
        auto kind = TokenKind::digits;
        decimal_digits(invalid_separator);
        if (!after_dot && offset + 1 < source.size() &&
            source[offset] == '.' && digit(source[offset + 1])) {
            kind = TokenKind::real;
            advance();
            decimal_digits(invalid_separator);
        }
        if (current && (current->value == U'e' || current->value == U'E')) {
            auto exponent = offset + 1;
            if (exponent < source.size() &&
                (source[exponent] == '+' || source[exponent] == '-'))
                ++exponent;
            if (exponent < source.size() && (digit(source[exponent]) || source[exponent] == '_')) {
                kind = TokenKind::real;
                while (offset < exponent)
                    advance();
                decimal_digits(invalid_separator);
            }
        }
        if (invalid_separator)
            return Diag{DiagId::invalid_literal, *invalid_separator,
                        "numeric separator '_' must be between decimal digits"};
        return kind;
    }

public:
    explicit Lexer(std::string_view input)
        : source(input), offset(bom_width(input)), current(decode_utf8(input.substr(offset))) {}

    Result<std::vector<Token>> scan(std::vector<Diag>* diagnostics) {
        std::vector<Token> tokens;
        auto emit_invalid = [&](Diag error) {
            tokens.push_back({TokenKind::invalid, {}, error.span});
            diagnostics->push_back(std::move(error));
        };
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
            if (source.substr(offset).starts_with("/*")) {
                if (auto status = block_comment(); !status) {
                    if (!diagnostics)
                        return status.error();
                    // An unterminated comment consumes the rest of the source.
                    diagnostics->push_back(status.error());
                    offset = source.size();
                }
                continue;
            }
            auto      start = offset;
            auto      start_line = line;
            TokenKind kind;
            if (identifier_start(current->value)) {
                kind = TokenKind::word;
                do {
                    advance();
                } while (current && identifier_continue(current->value));
                if (source.substr(start, offset - start) == "xor" && current &&
                    current->value == U'=') {
                    advance();
                    kind = TokenKind::punctuation;
                }
            } else if (current->value == U'"' || current->value == U'\'') {
                const auto quote = current->value;
                if (auto status = quoted_literal(quote); !status) {
                    if (!diagnostics)
                        return status.error();
                    emit_invalid(status.error());
                    continue;
                }
                kind = quote == U'\'' ? TokenKind::character : TokenKind::string;
            } else if (digit(current->value)) {
                auto numeric = number(!tokens.empty() && tokens.back().text == ".");
                if (!numeric) {
                    if (!diagnostics)
                        return numeric.error();
                    emit_invalid(numeric.error());
                    continue;
                }
                kind = *numeric;
            } else {
                auto c = current->value;
                advance();
                if (c < 0x21 || c > 0x7e) {
                    auto error = Diag{DiagId::invalid_character, {start, offset},
                                      "unrecognized source character"};
                    if (!diagnostics)
                        return error;
                    emit_invalid(std::move(error));
                    continue;
                }
                kind = TokenKind::punctuation;
                // Keep '>' separate for adjacent closing form applications.
                if (current) {
                    auto next = current->value;
                    if ((c == U':' && next == U':') || (c == U'.' && next == U'.') ||
                        ((c == U'=' || c == U'-') && next == U'>') ||
                        ((c == U'+' || c == U'-' || c == U'&' || c == U'|' || c == U'<') && c == next) ||
                        ((c == U'=' || c == U'!' || c == U'<' || c == U'+' || c == U'-' ||
                          c == U'*' || c == U'/' || c == U'%' || c == U'&' || c == U'|') &&
                         next == U'=')) {
                        advance();
                        if ((c == U'.' && next == U'.' && current && current->value == U'.') ||
                            (c == U'<' && next == U'=' && current && current->value == U'>'))
                            advance();
                        if (c == U'.' && next == U'.' && offset == start + 2 &&
                            current && current->value == U'=')
                            advance();
                        if (c == U'<' && next == U'<' && current && current->value == U'=')
                            advance();
                    }
                }
            }
            tokens.push_back({kind, source.substr(start, offset - start), {start, offset}, start_line});
        }
        if (offset != source.size()) {
            if (!diagnostics)
                return invalid_utf8();
            if (tokens.empty() || tokens.back().kind != TokenKind::invalid ||
                tokens.back().span.begin != offset)
                emit_invalid(invalid_utf8());
            offset = source.size();
        }
        tokens.push_back({TokenKind::end, {}, {offset, offset}, line});
        return tokens;
    }
};
} // namespace

Result<std::vector<Token>> lex(std::string_view source, std::vector<Diag>* diagnostics) {
    return Lexer(source).scan(diagnostics);
}
} // namespace islang
