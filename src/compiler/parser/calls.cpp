#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
// An attached '<' can open a form application at the current delimiter level.
void Parser::pair_angles() {
    std::vector<std::size_t> opens;
    std::vector<std::size_t> floors{0};
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        group_depths[i] = floors.size();
        auto text = tokens[i].text;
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

Result<ParsentRef> Parser::function_operand() {
    Scope scope;
    auto enclosing = std::exchange(expression_bindings, &scope.statements);
    auto value = expression();
    expression_bindings = enclosing;
    if (!value || scope.statements.empty())
        return value;
    auto begin = parsent[*value].span.begin;
    scope.tail = *value;
    return node(begin, std::move(scope));
}

Result<ParsentRef> Parser::parse_fn(std::size_t begin, bool* block_body) {
    std::vector<Span> operators;
    if (!take("("))
        return expected("expected parameter list");
    std::vector<std::vector<Parameter>> groups(1);
    if (token.text != ")") {
        for (;;) {
            if (take("...")) {
                groups.back().push_back({{}, node(previous().begin, Group{}), ParameterTail::rest});
                if (token.text != ";")
                    break;
            } else {
                std::optional<Name> label;
                if (token.kind == TokenKind::word && tokens[index + 1].text == ":") {
                    auto identifier = name();
                    if (!identifier)
                        return identifier.error();
                    label = std::move(identifier).value();
                    advance();
                }
                auto type = expression();
                if (!type)
                    return type.error();
                const auto tail = take("...") ? ParameterTail::repeat : ParameterTail::none;
                groups.back().push_back({std::move(label), *type, tail});
                if (tail != ParameterTail::none && token.text == ",")
                    return expected("variadic fn parameter must be last in its group");
            }
            if (take(";")) {
                use_sugar(Sugar::parameter_groups, previous());
                groups.emplace_back();
            } else if (!take(",")) {
                break;
            }
        }
    }
    if (!take(")"))
        return expected("expected ')' after fn parameters");
    std::optional<ParsentRef> result;
    if (take(":")) {
        operators.push_back(previous());
        auto type = type_operand();
        if (!type)
            return type.error();
        result = *type;
    } else if (token.text != "{" && token.text != "=>" && !labeled_block()) {
        return expected("expected fn result type or body");
    }

    std::optional<ParsentRef> body;
    std::optional<std::size_t> body_start;
    if (token.text == "{" || token.text == "=>" || labeled_block()) {
        const bool block = token.text != "=>";
        if (block_body)
            *block_body = block;
        body_start = token.span.begin;
        if (!block) {
            use_sugar(Sugar::fn_expression_body, token.span);
            advance();
            operators.push_back(previous());
        }
        auto value = block ? primary() : function_operand();
        if (!value)
            return value.error();
        body = *value;
    }

    // A written result belongs to the last group. For a definition, also
    // construct the intervening result types so explicit recursion can use them.
    const bool prototype = !body && std::ranges::any_of(groups, [](const auto& group) {
        return std::ranges::any_of(group, [](const auto& parameter) { return parameter.name.has_value(); });
    });
    auto type = result;
    auto next = body;
    for (auto i = groups.size(); i-- > 1;) {
        auto& parameters = groups[i];
        auto start = parameters.front().name ? parameters.front().name->span.begin
                                            : parsent[parameters.front().type].span.begin;
        if (body) {
            next = node(start, Fn{parameters, result, next}, {}, body_start);
            if (type) {
                for (auto& parameter : parameters)
                    parameter.name.reset();
                auto signature = node(start, Fn{std::move(parameters), type, {}});
                type = node(start, Group{signature});
            }
            result = type;
        } else {
            // A named prototype can still omit individual parameter names.
            if (prototype)
                for (auto& parameter : parameters)
                    if (!parameter.name && parameter.tail != ParameterTail::rest) {
                        auto position = parsent[parameter.type].span.begin;
                        parameter.name = Name{"_", {position, position}};
                    }
            auto signature = node(start, Fn{std::move(parameters), result, {}});
            result = node(start, Group{signature});
        }
    }
    return node(begin, Fn{std::move(groups.front()), result, next},
                std::move(operators), body_start);
}

bool Parser::fn_has_names(const Fn& signature) const {
    if (std::ranges::any_of(signature.parameters, [](const auto& parameter) {
            return parameter.name.has_value();
        }))
        return true;
    for (auto ref = signature.result; ref;) {
        if (const auto* next = std::get_if<Fn>(&parsent[*ref].as))
            return fn_has_names(*next);
        const auto* group = std::get_if<Group>(&parsent[*ref].as);
        if (!group)
            break;
        ref = group->inner;
    }
    return false;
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
            std::optional<ParsentRef> constraint;
            if (take(":")) {
                // The parameter list has its own delimiters, so a bar in a
                // constraint cannot close an enclosing sum type.
                const auto outer_sum = std::exchange(sum_boundary, std::nullopt);
                auto term = constraint_operand();
                sum_boundary = outer_sum;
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
            groups.back().push_back({std::move(label).value(), *constraint, tail});
            if (tail != ParameterTail::none && token.text == ",")
                return expected("variadic form parameter must be last in its group");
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

Result<ParsentRef> Parser::parse_constructor(Token keyword, bool* block_body) {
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
        auto underlying = type_operand();
        if (!underlying)
            return underlying.error();
        return node(begin, Type{*underlying}, {keyword.span});
    }
    if (is_pattern_keyword(keyword.text)) {
        auto term = parse_pattern();
        if (!term)
            return term.error();
        return node(begin, PatternExpression{*term}, {keyword.span});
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
    return nest_form(begin, std::move(parameters).value(), result, std::move(scope), {}, body_start);
}

std::optional<ParsentRef> Parser::try_form_application(ParsentRef callee, std::size_t begin,
                                              std::optional<ParsentRef> first,
                                              std::vector<Span> operators) {
    auto close = angle_closes[index];
    if (!close)
        return {};
    const auto& after = tokens[*close + 1];
    if ((after.kind == TokenKind::word && after.text != "else" && after.text != "in" &&
         after.text != "as" && after.text != "xor") ||
        after.kind == TokenKind::digits || after.kind == TokenKind::real ||
        after.kind == TokenKind::string)
        return {};

    const auto open       = index;
    const auto prior_end  = end;
    const auto node_count = parsent.nodes.size();
    const auto sugar_count = sugar_errors.size();
    const auto diagnostic_count = analysis_errors ? analysis_errors->size() : 0;
    const auto outer_end  = angle_end;
    angle_end             = close;
    std::vector<ParsentRef> arguments;
    if (first)
        arguments.push_back(*first);
    advance();
    operators.push_back(previous());

    bool valid = true;
    while (index != close) {
        auto argument = expression();
        if (!argument) {
            valid = false;
            break;
        }
        arguments.push_back(*argument);
        if (take(";")) {
            if (index == close) {
                valid = false;
                break;
            }
            const auto boundary = previous();
            use_sugar(Sugar::argument_groups, boundary);
            operators.push_back(boundary);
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

Result<ParsentRef> Parser::parse_call(ParsentRef callee, std::size_t begin,
                              std::optional<ParsentRef> first,
                              std::vector<Span> operators) {
    std::vector<ParsentRef> arguments;
    if (first)
        arguments.push_back(*first);
    if (take("(")) {
        operators.push_back(previous());
        if (token.text != ")") {
            for (;;) {
                auto arg = expression();
                if (!arg)
                    return arg.error();
                arguments.push_back(*arg);
                if (take(";")) {
                    const auto boundary = previous();
                    use_sugar(Sugar::argument_groups, boundary);
                    operators.push_back(boundary);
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
    return node(begin, Call{callee, std::move(arguments)}, std::move(operators));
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
