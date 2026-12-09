#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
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
    std::optional<ParsentRef> operation;
    if (is_patt_keyword(token.text) && tokens[index + 1].text == ":") {
        auto parsed = operator_pattern();
        if (!parsed)
            return parsed.error();
        operation = *parsed;
    } else if (token.text != ")") {
        for (;;) {
            if (take("...")) {
                groups.back().push_back({{}, node(previous().begin, Group{}), ParameterTail::rest});
                if (token.text != ";")
                    break;
            } else {
                std::optional<Name> label;
                bool external = false;
                if (token.kind == TokenKind::word && (tokens[index + 1].text == ":" ||
                    (tokens[index + 1].text == "!" && tokens[index + 2].text == ":"))) {
                    auto identifier = name();
                    if (!identifier)
                        return identifier.error();
                    label = std::move(identifier).value();
                    external = take("!");
                    advance();
                }
                auto type = expression(1, true, false);
                if (!type)
                    return type.error();
                const auto tail = take("...") ? ParameterTail::repeat : ParameterTail::none;
                std::optional<ParsentRef> initial;
                if (take("=")) {
                    if (!label || external || tail != ParameterTail::none)
                        return expected("default requires a named, non-external fixed parameter");
                    auto value = expression();
                    if (!value)
                        return value.error();
                    initial = *value;
                }
                groups.back().push_back({std::move(label), *type, tail, external, initial});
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
        if (block && token.text == "{" && tokens[index + 1].text == "..." &&
            tokens[index + 2].text == "}") {
            advance();
            const auto dots = token.span;
            advance();
            body = node(dots.begin, Stub{}, {dots});
            advance();
        } else if (!block && take("...")) {
            const auto dots = previous();
            body = node(dots.begin, Stub{}, {dots});
        } else {
            auto value = block ? primary() : function_operand();
            if (!value)
                return value.error();
            body = *value;
        }
        if (std::holds_alternative<Stub>(parsent[*body].as) && (!result || groups.size() != 1))
            return expected("fn stub requires one parameter group and an explicit result type");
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
                for (auto& parameter : parameters) {
                    parameter.name.reset();
                    parameter.initial.reset();
                }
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
    return node(begin, Fn{std::move(groups.front()), result, next, operation},
                std::move(operators), body_start);
}

bool Parser::fn_has_names(const Fn& signature) const {
    if (signature.operator_pattern)
        return true;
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
} // namespace islang::parser
