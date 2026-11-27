#pragma once
#include "lexer.hpp"
#include "diagnostics/result.hpp"

namespace islang {
class Parser {
    Lexer lexer;
public:
    Token token;
    explicit Parser(std::string_view source) : lexer(source), token(lexer.next()) {}
    void advance() { token = lexer.next(); }
    SourceSpan span() const { return token.span; }

    static Diagnostic fail(DiagnosticCode code, SourceSpan location, std::string message) {
        return {code, location, std::move(message)};
    }

    bool take(std::string_view word) {
        if (token.text != word) return false;
        advance();
        return true;
    }
    Status require(std::string_view word) {
        if (take(word)) return std::monostate{};
        return fail(DiagnosticCode::expected_token, span(), "expected '" + std::string(word) + "'");
    }
    Result<std::string> name() {
        if (token.kind != TokenKind::word || token.text == "let" || token.text == "mut" ||
            token.text == "use" || token.text == "struct")
            return fail(DiagnosticCode::expected_name, span(), "expected identifier");
        std::string result(token.text);
        advance();
        return result;
    }

};
}
