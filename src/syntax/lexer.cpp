#include "lexer.hpp"

namespace islang {
namespace {
bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool digit(char c) { return c >= '0' && c <= '9'; }
}

Token Lexer::next() {
    for (;;) {
        cursor = source.find_first_not_of(" \t\n\r", cursor);
        if (cursor == source.npos) cursor = source.size();
        if (!source.substr(cursor).starts_with("//")) break;
        cursor = source.find('\n', cursor);
    }
    auto start = cursor;
    TokenKind kind = TokenKind::end;
    if (cursor < source.size()) {
        kind = TokenKind::punctuation;
        char c = source[cursor++];
        if (letter(c)) {
            kind = TokenKind::word;
            while (cursor < source.size() && (letter(source[cursor]) || digit(source[cursor]))) ++cursor;
        } else if (digit(c)) {
            kind = TokenKind::digits;
            while (cursor < source.size() && digit(source[cursor])) ++cursor;
        } else if (c == ':' && cursor < source.size() && source[cursor] == ':') {
            ++cursor;
        }
    }
    return {kind, source.substr(start, cursor - start), {start, cursor}};
}
}
