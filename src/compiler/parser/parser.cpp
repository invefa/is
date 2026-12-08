#include "state.hpp"
#include <algorithm>
#include <iterator>
#include <utility>

namespace islang::parser {
Parser::Parser(const std::vector<Token>& input, Parsent& storage)
    : tokens(input), token(input.front()), parsent(storage), angle_closes(input.size()),
      group_closes(input.size()), group_depths(input.size()), lexical_bounds(input.size()) {
    pair_angles();
}

Result<Scope> Parser::run(std::vector<Diag>* diagnostics, FileControls* file) {
    analysis_errors = diagnostics;
    if (file)
        controls.restricted = file->restricted;
    bool has_sugars = false;
    while (starts_control("isprim") || starts_control("sugar") || starts_control("legacy_pattern")) {
        const auto start = index;
        const auto nodes = parsent.nodes.size();
        auto previous_controls = controls;
        const auto previous_label = root_label;
        const auto previous_sugars = has_sugars;
        if (auto status = file_control(has_sugars); !status) {
            if (!diagnostics)
                return status.error();
            diagnostics->push_back(status.error());
            controls = std::move(previous_controls);
            root_label = previous_label;
            has_sugars = previous_sugars;
            parsent.nodes.resize(nodes);
            recover_statement(start);
        }
    }
    auto result = block(false, false, diagnostics);
    if (!result)
        return result.error();
    if (!sugar_errors.empty()) {
        if (!diagnostics)
            return std::move(sugar_errors.front());
        diagnostics->insert(diagnostics->end(), std::make_move_iterator(sugar_errors.begin()),
                            std::make_move_iterator(sugar_errors.end()));
    }
    auto root = std::move(result).value();
    root.label = root_label;
    if (file)
        *file = std::move(controls);
    return root;
}

void Parser::advance() {
    end   = token.span.end;
    token = tokens[++index];
}

bool Parser::take(std::string_view text) {
    if (token.text != text)
        return false;
    advance();
    return true;
}

std::string Parser::found_token() const {
    if (token.kind == TokenKind::end)
        return "end of file";
    if (token.kind == TokenKind::string)
        return "a string literal";
    if (token.kind == TokenKind::character)
        return "a character literal";
    if (token.text.size() > 32)
        return "a long token";
    return "'" + std::string(token.text) + "'";
}

Diag Parser::expected(std::string text) const {
    if (text.starts_with("expected "))
        text += ", found " + found_token();
    return {DiagId::expected_token, token.span, std::move(text)};
}

Status Parser::terminate_statement(std::string_view description) {
    if (take(";"))
        return std::monostate{};
    auto diagnostic = Diag{DiagId::expected_token, {end, end},
                           "expected ';' after " + std::string(description)};
    if (!analysis_errors)
        return diagnostic;
    // The statement before the separator is complete. Keep its syntax so references
    // in the following statements can still be checked against that declaration.
    analysis_errors->push_back(std::move(diagnostic));
    return std::monostate{};
}

Span Parser::previous() const {
    return tokens[index - 1].span;
}

ParsentRef Parser::node(std::size_t begin, AstNodeAs form, std::vector<Span> operators,
                std::optional<std::size_t> body_start) {
    ParsentRef ref{parsent.nodes.size()};
    parsent.nodes.push_back({{begin, end}, std::move(form), std::move(operators), body_start});
    return ref;
}

void Parser::use_sugar(Sugar sugar, Span span) {
    if (controls.restricted && !controls.sugars.contains(sugar))
        sugar_errors.push_back({DiagId::invalid_operation, span,
            std::string(sugar_name(sugar)) + " requires #sugar in isprim"});
}

Result<Name> Parser::name() {
    if (!is_name(token))
        return Diag{DiagId::expected_name, token.span, "expected identifier, found " + found_token()};
    return take_name();
}

Result<Name> Parser::binding_name() {
    if (token.text == "_")
        return Diag{DiagId::expected_name, token.span, "'_' cannot be bound explicitly"};
    return name();
}

Name Parser::take_name() {
    Name result{std::string(token.text), token.span};
    advance();
    return result;
}

bool Parser::is_patt_keyword(std::string_view word) const {
    return word == "patt" || (controls.legacy_pattern && word == "pattern");
}

bool Parser::is_name(const Token& token) const {
    constexpr std::string_view reserved[]{
        "let", "mut", "enum", "union", "static", "use", "struct", "const", "space",
        "pub", "type", "as", "mod", "in", "xor", "fn", "form", "if", "match", "while", "loop",
        "return", "done", "break", "continue", "defer", "else", "true", "false", "concept",
    };
    return token.kind == TokenKind::word && !is_patt_keyword(token.text) &&
           std::ranges::find(reserved, token.text) == std::end(reserved);
}

Result<ParsentRef> Parser::fragment(std::size_t& consumed, Fragment kind, bool nested) {
    allow_external = nested || kind == Fragment::scope;
    Result<ParsentRef> result = [&]() -> Result<ParsentRef> {
        if (kind == Fragment::expression)
            return expression();
        if (kind == Fragment::scope)
            return scope_block(token.span.begin);
        auto identifier = name();
        if (!identifier)
            return identifier.error();
        const auto span = identifier->span;
        return node(span.begin, std::move(*identifier));
    }();
    consumed = index;
    return result;
}

void Parser::recover_statement(std::size_t start) {
    // Scan from the start of the failed statement so delimiters consumed
    // before the error still count towards its nesting depth.
    std::size_t braces = 0;
    for (auto i = start; i + 1 < tokens.size(); ++i) {
        const auto spelling = tokens[i].text;
        if (i > start && i >= index && braces == 0 &&
            (spelling == "use" || spelling == "pub" || spelling == "mod" ||
             spelling == "let" || spelling == "fn" || spelling == "form" ||
             spelling == "struct" || spelling == "const" || spelling == "#"))
        {
            while (index < i)
                advance();
            return;
        }
        if (spelling == "{")
            ++braces;
        if (spelling == "}" && braces)
            --braces;
        if (spelling == ";" && braces == 0 && i >= index) {
            while (index <= i)
                advance();
            return;
        }
    }
    while (token.kind != TokenKind::end)
        advance();
}
} // namespace islang::parser

namespace islang {
Result<parser::Parsent> parse(std::string_view source) {
    parser::Parsent parsent;
    auto root = parse_into(source, 0, parsent);
    if (!root)
        return root.error();
    parsent.root = std::move(root).value();
    return parsent;
}

Result<parser::ParsentRef> parse_fragment(std::span<const parser::Lexeme> input,
    parser::Parsent& parsent, std::size_t& consumed, parser::Fragment kind, bool nested) {
    if (input.empty())
        return Diag{DiagId::expected_token, {}, "expected an external argument"};
    std::vector<Token> tokens;
    tokens.reserve(input.size() + 1);
    for (const auto& lexeme : input)
        tokens.push_back({lexeme.kind, lexeme.spelling, lexeme.span, lexeme.line});
    const auto end = input.back().span.end;
    tokens.push_back({TokenKind::end, {}, {end, end}, input.back().line});
    const auto saved = parsent.nodes.size();
    auto result = parser::Parser(tokens, parsent).fragment(consumed, kind, nested);
    if (!result)
        parsent.nodes.resize(saved);
    return result;
}

Result<parser::Scope> parse_into(std::string_view source, std::size_t origin,
                                 parser::Parsent& parsent, std::vector<Diag>* diagnostics,
                                 parser::FileControls* controls) {
    const auto first_diagnostic = diagnostics ? diagnostics->size() : 0;
    auto tokens = lex(source, diagnostics);
    if (!tokens) {
        auto diagnostic = tokens.error();
        diagnostic.span.begin += origin;
        diagnostic.span.end += origin;
        return diagnostic;
    }
    auto input = std::move(tokens).value();
    if (diagnostics) {
        for (auto i = first_diagnostic; i < diagnostics->size(); ++i) {
            (*diagnostics)[i].span.begin += origin;
            (*diagnostics)[i].span.end += origin;
        }
    }
    for (auto& token : input) {
        token.span.begin += origin;
        token.span.end += origin;
    }
    return parser::Parser(input, parsent).run(diagnostics, controls);
}
} // namespace islang
