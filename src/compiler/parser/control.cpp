#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::control_label() {
    const auto begin = token.span.begin;
    if (take(":") || token.text == "(") {
        if (!take("("))
            return expected("expected '(' before computed control label");
        auto label = expression();
        if (!label)
            return label.error();
        if (!take(")"))
            return expected("expected ')' after computed control label");
        return node(begin, Group{*label});
    }
    if (!take("@"))
        return expected("expected a name entity for the control label");
    const auto marker = previous();
    auto spelling = name();
    if (!spelling)
        return spelling.error();
    const auto operand_start = spelling->span.begin;
    auto operand = node(operand_start, std::move(spelling).value());
    return node(begin, Retain{operand, false}, {marker});
}

bool Parser::ignored_label(std::optional<ParsentRef> label) const {
    if (!label)
        return false;
    const auto* retained = std::get_if<Retain>(&parsent[*label].as);
    const auto* name = retained ? std::get_if<Name>(&parsent[retained->operand].as) : nullptr;
    return name && name->text == "_";
}

bool Parser::starts_control_label() const {
    return (token.text == ":" && tokens[index + 1].text == "(") ||
           (token.text == "@" && is_name(tokens[index + 1]));
}

bool Parser::labeled_block(std::size_t offset) const {
    const auto start = index + offset;
    if (tokens[start].text == ":" && tokens[start + 1].text == "(")
        return true;
    return tokens[start].text == "@" && is_name(tokens[start + 1]) &&
           tokens[start + 2].text == "{";
}

Result<ParsentRef> Parser::scope_block(std::size_t begin, std::optional<ParsentRef> label) {
    if (!take("{"))
        return expected("expected '{'");
    const auto body_start = previous().begin;
    auto body = block(true);
    if (!body)
        return body.error();
    if (!take("}"))
        return expected("expected '}'");
    auto result = std::move(body).value();
    result.label = label;
    result.introduces_done = !ignored_label(label);
    return node(begin, std::move(result), {}, body_start);
}

Result<Scope> Parser::block(bool braced, bool members,
                    std::vector<Diag>* diagnostics) {
    struct Restore { bool& flag; bool saved; ~Restore() { flag = saved; } };
    const Restore policy{allow_unowned_region, allow_unowned_region};
    Scope body;
    while (token.kind != TokenKind::end && !(braced && token.text == "}")) {
        const auto start = index;
        const auto nodes = parsent.nodes.size();
        const auto sugars = sugar_errors.size();
        const auto statements = body.statements.size();
        auto result = statement(body, braced, members);
        if (result) {
            if (!*result)
                break;
            continue;
        }
        if (!diagnostics)
            return result.error();
        if (token.kind != TokenKind::invalid || result.error().span.begin != token.span.begin)
            diagnostics->push_back(result.error());
        parsent.nodes.resize(nodes);
        sugar_errors.resize(sugars);
        body.statements.resize(statements);
        angle_end.reset();
        recover_statement(start);
    }
    return body;
}

Result<ParsentRef> Parser::parse_const(std::size_t begin, bool allow_struct_init) {
    const Span keyword{begin, begin + 5};
    std::optional<ParsentRef> label;
    if (labeled_block()) {
        auto marker = control_label();
        if (!marker)
            return marker.error();
        label = *marker;
    }
    if (!take("{")) {
        // Parentheses within the operand group terms; they do not end const.
        auto enclosing = std::exchange(expression_bindings, nullptr);
        auto operand = expression(1, allow_struct_init);
        expression_bindings = enclosing;
        if (!operand)
            return operand.error();
        return node(begin, ConstExpr{*operand}, {keyword});
    }
    const auto body_start = previous().begin;
    auto body = block(true);
    if (!body)
        return body.error();
    if (!take("}"))
        return expected("expected '}'");
    auto result = std::move(body).value();
    result.label = label;
    result.introduces_done = !ignored_label(label);
    return node(begin, ConstScope{std::move(result)}, {keyword}, body_start);
}

Result<ParsentRef> Parser::parse_match(std::size_t begin, Span keyword) {
    std::optional<ParsentRef> marker;
    if (starts_control_label()) {
        use_sugar(Sugar::control_label_prefix, token.span);
        auto label = control_label();
        if (!label)
            return label.error();
        marker = *label;
    }
    auto subject = expression(1, false);
    if (!subject)
        return subject.error();
    if (!take("{"))
        return expected("expected '{' after match subject");
    auto body_start = previous().begin;
    Match match{*subject, {}};
    std::vector<Span> operators{keyword, previous()};
    while (token.text != "}") {
        auto pattern = parse_patt(true);
        if (!pattern)
            return pattern.error();
        if (!take("=>"))
            return expected("expected '=>' after match pattern");
        operators.push_back(previous());
        auto value = expression();
        if (!value)
            return value.error();
        match.arms.push_back({*pattern, *value});
        if (!take(",") && !take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after match arms");
    operators.push_back(previous());
    auto result = node(begin, std::move(match), std::move(operators), body_start);
    if (!marker)
        return result;
    Scope marked;
    marked.label = marker;
    marked.tail = result;
    return node(begin, std::move(marked));
}

Result<ParsentRef> Parser::parse_control(std::size_t begin, bool is_while) {
    std::vector<Span> operators{previous()};
    std::optional<ParsentRef> label;
    if (starts_control_label()) {
        if (!is_while)
            use_sugar(Sugar::control_label_prefix, token.span);
        auto marker = control_label();
        if (!marker)
            return marker.error();
        label = *marker;
    }
    bool parenthesized = take("(");
    const auto first_condition_node = parsent.nodes.size();
    // A brace immediately after an unparenthesized condition starts the arm.
    auto condition = expression(1, parenthesized);
    if (!condition)
        return condition.error();
    if (parenthesized && !take(")"))
        return expected("expected ')' after condition");
    const bool group_condition = parenthesized &&
        std::any_of(parsent.nodes.begin() + first_condition_node, parsent.nodes.end(),
                    [](const AstNode& item) { return std::holds_alternative<BracedInit>(item.as); });
    if (!is_while) {
        auto arm = [&]() -> Result<ParsentRef> {
            if (token.text == "{" || labeled_block())
                return primary();
            if (!parenthesized)
                return expected("expected '{' to start an if branch");
            use_sugar(Sugar::unbraced_if_arm, token.span);
            const auto start = token.span.begin;
            Scope scope;
            scope.introduces_done = false;
            auto enclosing = std::exchange(expression_bindings, &scope.statements);
            auto value = expression();
            expression_bindings = enclosing;
            if (!value)
                return value.error();
            scope.tail = *value;
            return node(start, std::move(scope));
        };
        auto body = arm();
        if (!body)
            return body.error();
        std::optional<ParsentRef> alternative;
        if (take("else")) {
            operators.push_back(previous());
            auto parsed = arm();
            if (!parsed)
                return parsed.error();
            alternative = *parsed;
        }
        auto result = node(begin, Conditional{*condition, *body, alternative, group_condition},
                           std::move(operators));
        if (!label)
            return result;
        Scope labeled;
        labeled.label = label;
        labeled.tail = result;
        return node(begin, std::move(labeled));
    }
    if (!parenthesized && token.text != "{" && !labeled_block())
        return expected("expected '{' after condition");

    auto body = parenthesized ? expression() : primary();
    if (!body)
        return body.error();

    std::optional<ParsentRef> alternative;
    if (take("else")) {
        operators.push_back(previous());
        if (!parenthesized && token.text != "{" && token.text != "if" && !labeled_block())
            return expected("expected '{' or if after else");
        auto arm = parenthesized ? expression() : primary();
        if (!arm)
            return arm.error();
        alternative = *arm;
    }
    return node(begin, While{*condition, *body, alternative, !parenthesized, label},
                std::move(operators));
}

Result<ParsentRef> Parser::parse_exit(std::size_t begin, ExitKind kind) {
    auto keyword = previous();
    Exit exit{kind, {}};
    if (kind != ExitKind::return_ && take(":")) {
        auto marker = control_label();
        if (!marker)
            return marker.error();
        exit.label = *marker;
    }
    if (kind == ExitKind::continue_)
        return node(begin, exit, {keyword});
    if (token.kind != TokenKind::end && token.text != ";" && token.text != "}" &&
        token.text != ")" && token.text != "," && token.text != "else" && index != angle_end)
    {
        auto value = expression();
        if (!value)
            return value.error();
        exit.value = *value;
    }
    return node(begin, exit, {keyword});
}
} // namespace islang::parser
