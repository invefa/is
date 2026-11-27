#include "parser.hpp"
#include "lexer.hpp"

namespace islang {
namespace {
using namespace syntax;
class Parser {
    const std::vector<Token>& tokens;
    std::size_t index{};
    Token token;
    std::size_t end{};
    Tree tree;

    void advance() { end = token.span.end; token = tokens[++index]; }
    bool take(std::string_view text) {
        if (token.text != text) return false;
        advance();
        return true;
    }
    Diagnostic expected(std::string text) const {
        return {DiagnosticCode::expected_token, token.span, std::move(text)};
    }
    Result<Name> name() {
        if (token.kind != TokenKind::word || token.text == "let" || token.text == "mut" ||
            token.text == "use" || token.text == "struct")
            return Diagnostic{DiagnosticCode::expected_name, token.span, "expected identifier"};
        Name result{std::string(token.text), token.span};
        advance();
        return result;
    }
    Ref node(std::size_t begin, Form form) {
        Ref ref{tree.nodes.size()};
        tree.nodes.push_back({{begin, end}, std::move(form)});
        return ref;
    }
    Result<Ref> path() {
        auto begin = token.span.begin;
        Path path;
        do {
            auto part = name();
            if (!part) return part.error();
            path.names.push_back(std::move(part).value());
        } while (take("::"));
        return node(begin, std::move(path));
    }
    Result<Ref> primary() {
        auto begin = token.span.begin;
        if (take("let")) return region_form(begin);
        if (take("(")) {
            Group group;
            if (!take(")")) {
                auto inner = expression();
                if (!inner) return inner.error();
                group.inner = *inner;
                if (!take(")")) return expected("expected ')'");
            }
            return node(begin, group);
        }
        bool structure = take("struct");
        if (structure || token.text == "{") {
            if (!take("{")) return expected("expected '{'");
            auto body = block(true);
            if (!body) return body.error();
            if (!take("}")) return expected("expected '}'");
            if (structure) return node(begin, Struct{std::move(body).value()});
            return node(begin, std::move(body).value());
        }
        bool negative = take("-");
        if (negative || token.kind == TokenKind::digits) {
            if (token.kind != TokenKind::digits) return expected("expected integer digits");
            std::string spelling = negative ? "-" : "";
            spelling += token.text;
            advance();
            return node(begin, Number{std::move(spelling)});
        }
        return path();
    }
    static int precedence(std::string_view op) {
        if (op == "+" || op == "-") return 1;
        if (op == "*" || op == "/") return 2;
        return 0;
    }
    Result<Ref> expression(int minimum = 1) {
        auto begin = token.span.begin;
        auto lhs = primary();
        if (!lhs) return lhs.error();
        while (precedence(token.text) >= minimum) {
            auto op = token;
            advance();
            auto rhs = expression(precedence(op.text) + 1);
            if (!rhs) return rhs.error();
            lhs = node(begin, Binary{op.text.front(), op.span, *lhs, *rhs});
        }
        return lhs;
    }
    Result<Ref> region_form(std::size_t begin) {
        bool mut = take("mut");
        if (!take(":")) return expected("expected ':'");
        Let let{mut, {}, {}};
        if (token.text != "=") {
            auto type = path();
            if (!type) return type.error();
            let.type = *type;
        }
        if (take("=")) {
            auto initial = expression();
            if (!initial) return initial.error();
            let.initial = *initial;
        }
        return node(begin, let);
    }
    Result<Block> block(bool braced) {
        Block body;
        while (token.kind != TokenKind::end && !(braced && token.text == "}")) {
            if (token.text == "use") {
                advance();
                auto label = name();
                if (!label) return label.error();
                if (!take("=")) return expected("expected '='");
                auto value = expression();
                if (!value) return value.error();
                body.statements.emplace_back(Declaration{std::move(label).value(), *value});
            } else {
                auto lhs = expression();
                if (!lhs) return lhs.error();
                if (take("=")) {
                    auto rhs = expression();
                    if (!rhs) return rhs.error();
                    body.statements.emplace_back(Assignment{*lhs, *rhs});
                } else if (token.text == ";") {
                    if (std::holds_alternative<Let>(tree[*lhs].form))
                        body.statements.emplace_back(Declaration{std::nullopt, *lhs});
                    else body.statements.emplace_back(ExpressionStatement{*lhs});
                }
                else {
                    if (token.kind != TokenKind::end && !(braced && token.text == "}"))
                        return expected("unexpected token after result");
                    body.tail = *lhs;
                    break;
                }
            }
            if (!take(";")) return expected("expected ';'");
        }
        return body;
    }
public:
    explicit Parser(const std::vector<Token>& input) : tokens(input), token(input.front()) {}
    Result<Tree> run() {
        auto root = block(false);
        if (!root) return root.error();
        tree.root = std::move(root).value();
        return std::move(tree);
    }
};
}
Result<syntax::Tree> parse(std::string_view source) {
    auto tokens = lex(source);
    if (!tokens) return tokens.error();
    return Parser(*tokens).run();
}
}
