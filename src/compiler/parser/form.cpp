#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
// An attached '<' can open a form application at the current delimiter level.
void Parser::pair_angles() {
    std::vector<std::size_t> opens;
    std::vector<std::size_t> floors{0};
    std::vector<std::size_t> lexical_depths;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        group_depths[i] = floors.size();
        auto text = tokens[i].text;
        const auto next = i + 1 < tokens.size() ? tokens[i + 1].text : std::string_view{};
        if ((text == "patt" || text == "pattern") && next == "$") {
            lexical_depths.push_back(floors.size());
            group_depths[++i] = floors.size();
            continue;
        }
        const bool in_lexical_pattern = !lexical_depths.empty() && lexical_depths.back() == floors.size();
        if (in_lexical_pattern && (text == ")" || text == ">" || text == ";" ||
                text == "," || text == "=" || text == "=>" || text == "}"))
            lexical_depths.pop_back();
        if (text == "$" && in_lexical_pattern && !next.empty()) {
            group_depths[++i] = floors.size(); // The next token is quoted by the pattern.
            continue;
        }
        if (text == "$" && next == "[") {
            std::size_t depth = 0;
            const auto open = i;
            while (++i < tokens.size()) {
                group_depths[i] = floors.size() + 1;
                if (lexical_escape(i)) {
                    group_depths[++i] = floors.size() + 1;
                    continue;
                }
                if (tokens[i].text == "[")
                    ++depth;
                if (tokens[i].text == "]" && --depth == 0) {
                    lexical_ends[open] = i;
                    break;
                }
            }
            continue;
        }
        if (text == "(" || text == "[" || text == "{") {
            floors.push_back(opens.size());
        } else if (text == ")" || text == "]" || text == "}") {
            if (floors.size() > 1) {
                opens.resize(floors.back());
                floors.pop_back();
            }
        } else if (text == "<") {
            const auto prior = i == 0 ? std::string_view{} : tokens[i - 1].text;
            if (i == 0 || tokens[i - 1].span.end == tokens[i].span.begin ||
                prior == "=" || prior == "=>" || prior == "<=>" || prior == "," ||
                prior == "(" || prior == "[" || prior == "<" || prior == ":" ||
                prior == "patt" || prior == "pattern" || prior == "done" || prior == "return" ||
                prior == "in" || prior == "{" || prior == ";" || prior == "|")
                opens.push_back(i);
        } else if (text == ">" && opens.size() > floors.back()) {
            if (starts_right_shift(i, opens.size() - floors.back())) {
                ++i;
                continue;
            }
            angle_closes[opens.back()] = i;
            opens.pop_back();
        }
    }
}

bool Parser::starts_right_shift(std::size_t i, std::size_t depth) const {
    if (i + 2 >= tokens.size() || tokens[i + 1].text != ">" ||
        tokens[i].span.end != tokens[i + 1].span.begin)
        return false;
    const auto& rhs = tokens[i + 2];
    if (rhs.kind == TokenKind::digits || rhs.kind == TokenKind::real)
        return true;
    if (rhs.kind == TokenKind::word)
        return rhs.text != "in" && rhs.text != "as" && rhs.text != "else" && rhs.text != "xor";
    return depth == 1 && rhs.text == "(";
}

Result<Parser::FormGroups> Parser::form_parameters(bool default_type) {
    if (!take("<"))
        return expected("expected '<' after form");
    FormGroups groups(1);
    while (token.text != ">") {
        if (take("...")) {
            const auto at = previous();
            groups.back().push_back({Name{"_", at}, kind_term("pattern", at.begin), ParameterTail::rest});
            if (token.text != ";")
                break;
        } else {
            auto label = name();
            if (!label)
                return label.error();
            const bool external = take("!");
            std::optional<ParsentRef> constraint;
            if (take(":")) {
                // The parameter list has its own delimiters, so a bar in a
                // constraint cannot close an enclosing sum type.
                const auto outer_bar = std::exchange(bar_boundary, std::nullopt);
                auto term = constraint_operand();
                bar_boundary = outer_bar;
                if (!term)
                    return term.error();
                constraint = *term;
            } else if (default_type) {
                use_sugar(Sugar::form_type_omission, label->span);
                constraint = kind_term("type", label->span.end);
            } else {
                return expected("expected ':' after form parameter");
            }
            const auto tail = take("...") ? ParameterTail::repeat : ParameterTail::none;
            groups.back().push_back({std::move(label).value(), *constraint, tail, external});

        }
        if (take(";")) {
            use_sugar(Sugar::parameter_groups, previous());
            if (token.text == ">")
                return expected("expected form parameter group after ';'");
            groups.emplace_back();
        } else if (!take(",")) {
            break;
        }
    }
    if (!take(">"))
        return expected("expected '>' after form parameters");
    return groups;
}

ParsentRef Parser::nest_form(std::size_t begin, FormGroups groups, std::optional<ParsentRef> result,
                     std::variant<ParsentRef, Scope> body, std::vector<Span> operators,
                     std::optional<std::size_t> body_start) {
    for (auto i = groups.size(); i-- > 1;) {
        auto start = groups[i].front().name.span.begin;
        body = node(start, Form{std::move(groups[i]), result, std::move(body)}, {}, body_start);
        result = kind_term("form", start);
    }
    return node(begin, Form{std::move(groups.front()), result, std::move(body)},
                std::move(operators), body_start);
}

bool Parser::entity_constructor(std::string_view keyword) {
    return keyword == "struct" || keyword == "enum" || keyword == "union" ||
           keyword == "space" || keyword == "type" || keyword == "fn" || keyword == "concept";
}

Result<ParsentRef> Parser::parse_constructor(Token keyword, bool* block_body,
                                             bool allow_struct_init) {
    const auto begin = keyword.span.begin;
    if (keyword.text == "struct")
        return parse_struct(begin);
    if (keyword.text == "enum")
        return parse_enum(begin);
    if (keyword.text == "fn")
        return parse_fn(begin, block_body);
    if (keyword.text == "concept")
        return parse_concept(begin, keyword.span);
    if (keyword.text == "type") {
        auto underlying = expression(1, allow_struct_init, false);
        if (!underlying)
            return underlying.error();
        return node(begin, Type{*underlying}, {keyword.span});
    }
    if (is_patt_keyword(keyword.text)) {
        if (token.text == "$" && keyword.span.end == token.span.begin)
            return lexical_pattern(keyword);
        auto term = parse_patt();
        if (!term)
            return term.error();
        return node(begin, PattExpression{*term}, {keyword.span});
    }
    return parse_container(begin, keyword.text == "space");
}

Result<ParsentRef> Parser::parse_form(std::size_t begin, bool* block_body) {
    auto parameters = form_parameters();
    if (!parameters)
        return parameters.error();
    std::optional<ParsentRef> result;
    if (take(":")) {
        auto term = constraint_operand(true);
        if (!term)
            return term.error();
        result = *term;
    }
    if (take("=>")) {
        auto arrow = previous();
        use_sugar(Sugar::form_expression_body, arrow);
        auto enclosing = std::exchange(expression_bindings, nullptr);
        auto body = expression();
        expression_bindings = enclosing;
        if (!body)
            return body.error();
        return nest_form(begin, std::move(parameters).value(), result, *body, {arrow}, arrow.begin);
    }
    std::optional<ParsentRef> label;
    if (labeled_block()) {
        auto marker = control_label();
        if (!marker)
            return marker.error();
        label = *marker;
    }
    if (!take("{"))
        return expected("expected '=>' or '{' for form body");
    if (block_body)
        *block_body = true;
    const auto body_start = previous().begin;
    auto body = block(true);
    if (!body)
        return body.error();
    if (!take("}"))
        return expected("expected '}' after form body");
    auto scope = std::move(body).value();
    scope.label = label;
    scope.introduces_done = !ignored_label(label);
    return nest_form(begin, std::move(parameters).value(), result, std::move(scope), {}, body_start);
}

std::optional<ParsentRef> Parser::try_form_application(ParsentRef callee, std::size_t begin,
                                              std::optional<ParsentRef> first,
                                              std::vector<Span> operators) {
    auto close = angle_closes[index];
    if (!close)
        return {};
    const auto& after = tokens[*close + 1];
    const bool slot = std::any_of(tokens.begin() + index + 1, tokens.begin() + *close,
        [](const auto& token) { return token.text == "_"; });
    if (!slot && ((after.kind == TokenKind::word && after.text != "else" && after.text != "in" &&
         after.text != "as" && after.text != "xor") ||
        after.kind == TokenKind::digits || after.kind == TokenKind::real ||
        after.kind == TokenKind::string || after.kind == TokenKind::character))
        return {};

    const auto open       = index;
    const auto prior_end  = end;
    const auto node_count = parsent.nodes.size();
    const auto sugar_count = sugar_errors.size();
    const auto diagnostic_count = analysis_errors ? analysis_errors->size() : 0;
    const auto outer_end  = angle_end;
    angle_end             = close;
    std::vector<ParsentRef> arguments;

    advance();
    operators.push_back(previous());

    bool valid = true;
    while (index != close) {
        auto argument = expression();
        if (!argument) {
            valid = false;
            break;
        }
        append_argument(arguments, *argument, first);
        if (take(";")) {
            if (index == close) {
                valid = false;
                break;
            }
            const auto boundary = previous();
            use_sugar(Sugar::argument_groups, boundary);
            operators.push_back(boundary);
            prepend_argument(arguments, first);
            callee = node(begin, FormApplication{callee, std::move(arguments)},
                          std::move(operators));
            arguments.clear();
            operators = {boundary};
        } else if (!take(",")) {
            break;
        }
    }
    angle_end = outer_end;
    if (valid && index == close) {
        advance();
        operators.push_back(previous());
        prepend_argument(arguments, first);
        return node(begin, FormApplication{callee, std::move(arguments)}, std::move(operators));
    }

    // An unmatched comparison must leave the ordinary infix parse intact.
    parsent.nodes.resize(node_count);
    sugar_errors.resize(sugar_count);
    if (analysis_errors)
        analysis_errors->resize(diagnostic_count);
    index = open;
    token = tokens[open];
    end   = prior_end;
    angle_closes[open].reset();
    return {};
}
} // namespace islang::parser
