#include "state.hpp"
#include "compiler/syntax/operators.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::parse_call(ParsentRef callee, std::size_t begin,
                              std::optional<ParsentRef> first,
                              std::vector<Span> operators) {
    std::vector<ParsentRef> arguments;
    if (take("(")) {
        operators.push_back(previous());
        if (token.text != ")") {
            for (;;) {
                auto arg = expression();
                if (!arg)
                    return arg.error();
                append_argument(arguments, *arg, first);
                if (take(";")) {
                    const auto boundary = previous();
                    use_sugar(Sugar::argument_groups, boundary);
                    operators.push_back(boundary);
                    prepend_argument(arguments, first);
                    callee = node(begin, Call{callee, std::move(arguments)}, std::move(operators));
                    arguments.clear();
                    operators = {boundary};
                } else if (!take(",")) {
                    break;
                }
            }
        }
        if (!take(")"))
            return expected("expected ')'");
        operators.push_back(previous());
    }
    prepend_argument(arguments, first);
    return node(begin, Call{callee, std::move(arguments)}, std::move(operators));
}

void Parser::append_argument(std::vector<ParsentRef>& arguments, ParsentRef argument,
                             std::optional<ParsentRef>& first) const {
    const auto* name = std::get_if<Name>(&parsent[argument].as);
    if (first && name && !name->builtin && name->text == "_") {
        arguments.push_back(*first);
        first.reset();
    } else {
        arguments.push_back(argument);
    }
}

void Parser::prepend_argument(std::vector<ParsentRef>& arguments, std::optional<ParsentRef>& first) {
    if (!first)
        return;
    arguments.insert(arguments.begin(), *first);
    first.reset();
}

bool Parser::lexical_escape(std::size_t position) const {
    if (tokens[position].text != "$" || position + 1 >= tokens.size())
        return false;
    const auto& next = tokens[position + 1];
    return tokens[position].span.end == next.span.begin &&
           (next.text == "$" || !closing_delimiter(next.text).empty() || is_closing_delimiter(next.text));
}

Parser::LexicalBoundary Parser::lexical_boundary(std::size_t start) const {
    std::vector<std::string_view> closing{"}"};
    for (auto i = start + 2; tokens[i].kind != TokenKind::end; ++i) {
        if (lexical_escape(i)) {
            ++i;
            continue;
        }
        const auto spelling = tokens[i].text;
        if (auto end = closing_delimiter(spelling); !end.empty()) {
            closing.push_back(end);
        } else if (is_closing_delimiter(spelling)) {
            if (spelling != closing.back())
                return {i, closing.back()};
            closing.pop_back();
            if (closing.empty())
                return {i};
        }
    }
    return {tokens.size() - 1, closing.back()};
}

Result<ParsentRef> Parser::lexical_input() {
    const auto marker = token.span;
    const auto bounds = lexical_bounds[index].value_or(LexicalBoundary{index, "}"});
    if (!bounds.expected.empty())
        return Diag{DiagId::expected_token, tokens[bounds.end].span,
                    "expected '" + std::string(bounds.expected) + "' to balance lexical input"};
    advance();
    std::vector<Span> operators{marker, token.span};
    advance(); // {
    LexicalInput input;
    while (index < bounds.end) {
        const auto begin = token.span.begin;
        if (lexical_escape(index)) {
            operators.push_back(token.span);
            advance();
            operators.push_back(token.span);
        }
        input.tokens.push_back({token.kind, std::string(token.text), {begin, token.span.end}, token.line});
        advance();
    }
    advance(); // }
    operators.push_back(previous());
    return node(marker.begin, std::move(input), std::move(operators));
}

bool Parser::starts_external(ParsentRef callee) const {
    if (!allow_external || exit_label_boundary == boundary() || token.span.begin <= end ||
        token.kind == TokenKind::end ||
        token.text == "_")
        return false;
    const auto& head = parsent[callee].as;
    if (!std::holds_alternative<Name>(head) && !std::holds_alternative<Path>(head) &&
        !std::holds_alternative<Group>(head) && !std::holds_alternative<Call>(head) &&
        !std::holds_alternative<FormApplication>(head))
        return false;
    return is_name(token) || token.kind == TokenKind::digits || token.kind == TokenKind::real ||
           token.kind == TokenKind::string || token.kind == TokenKind::character ||
           token.text == "true" || token.text == "false" ||
           (token.text == "$" && tokens[index + 1].text == "{");
}

Result<ParsentRef> Parser::external_application(ParsentRef callee, std::size_t begin) {
    use_sugar(Sugar::external_application, token.span);
    ExternalApplication application{callee, {}};
    const auto depth = group_depths[index];
    while (token.kind != TokenKind::end && index != angle_end) {
        if (group_depths[index] == depth &&
            (token.text == ";" || token.text == "," || token.text == "}" ||
             token.text == ")" || token.text == "]" || token.text == "else" ||
             token.text == "=>" || token.text == "<=>" || closes_bar_list()))
            break;
        const auto limit = token.text == "<" && angle_closes[index]
            ? *angle_closes[index] : index;
        do {
            application.input.push_back({token.kind, std::string(token.text), token.span, token.line});
            advance();
        } while (index <= limit);
    }
    return node(begin, std::move(application));
}

Result<ParsentRef> Parser::parse_call_sugar(ParsentRef first, std::size_t begin) {
    const bool wrapper = token.text == "->";
    const auto op = token.span;
    use_sugar(wrapper ? Sugar::wrapper_call : Sugar::reversed_form_call, op);
    advance();
    auto callee = token.text == "(" ? primary(false) : path();
    if (!callee)
        return callee.error();
    if (wrapper)
        return parse_call(*callee, begin, first, {op});
    if (token.text == "<") {
        if (auto application = try_form_application(*callee, begin, first, {op}))
            return *application;
    }
    return node(begin, FormApplication{*callee, {first}}, {op});
}
} // namespace islang::parser
