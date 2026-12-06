#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
ParsentRef Parser::implicit_subject(std::size_t at) {
    auto ref = ParsentRef{parsent.nodes.size()};
    parsent.nodes.push_back({{at, at}, Name{"_", {at, at}}});
    return ref;
}

bool Parser::starts_binding() const {
    if (token.text == "use" || token.text == "pub")
        return true;
    if (token.kind == TokenKind::end)
        return false;
    if (token.text == "!" && tokens[index + 1].text == "pub")
        return true;
    auto word = tokens[index + (token.text == "form" && tokens[index + 1].text == "!" ? 2 : 1)].kind == TokenKind::word;
    if (token.text == "let") {
        const auto start = index + (tokens[index + 1].text == "mut" ? 2 : 1);
        return tokens[start].text != ":" && tokens[start].text != "=";
    }
    return word && (token.text == "fn" || token.text == "form" ||
                    token.text == "struct" || token.text == "enum" || token.text == "union" ||
                    token.text == "space" || (token.text == "type" && tokens[index + 2].text == "=") ||
                    (token.text == "const" && tokens[index + 2].text == "="));
}

Result<ParsentRef> Parser::parse_braced_init(ParsentRef type, std::size_t begin, Span open) {
    bool uses_subject = false;
    auto enclosing = constructor_subject_used;
    constructor_subject_used = &uses_subject;
    auto result = initializer(type, begin, open, uses_subject);
    constructor_subject_used = enclosing;
    return result;
}

Result<ParsentRef> Parser::initializer(ParsentRef type, std::size_t begin, Span open,
                               const bool& uses_subject) {
    BracedInit init{type, {}};
    Scope body;
    bool scoped = false;
    while (token.text != "}") {
        scoped |= starts_binding();
        if (is_name(token) && tokens[index + 1].text == ":") {
            auto label = name();
            if (!label)
                return label.error();
            auto colon = token.span;
            use_sugar(Sugar::field_initializer, colon);
            advance();
            auto rhs = expression();
            if (!rhs)
                return rhs.error();
            auto base = implicit_subject(label->span.begin);
            auto name_span = label->span;
            auto field = ParsentRef{parsent.nodes.size()};
            parsent.nodes.push_back({name_span, std::move(label).value()});
            auto lhs = ParsentRef{parsent.nodes.size()};
            parsent.nodes.push_back({name_span, Dot{base, field}});
            body.statements.emplace_back(Assignment{lhs, *rhs, colon, {}, true});
            scoped = true;
        } else if (starts_binding()) {
            auto item = statement(body, true, false);
            if (!item)
                return item.error();
            continue;
        } else {
            auto arg = expression(1, true, false);
            if (!arg)
                return arg.error();
            auto op = statement_operator();
            if (assignment(op.text)) {
                auto item = parse_assignment(*arg, op);
                if (!item)
                    return item.error();
                body.statements.emplace_back(std::move(item).value());
                scoped = true;
            } else if (std::holds_alternative<Solve>(parsent[*arg].as)) {
                if (token.text == "}")
                    init.fn_tail = *arg;
                body.statements.emplace_back(DoStmt{*arg, true});
                scoped = true;
            } else if ((scoped || token.text == ";")) {
                if (token.text == "}")
                    init.fn_tail = *arg;
                body.statements.emplace_back(DoStmt{*arg});
                scoped = true;
            } else {
                init.arguments.push_back(*arg);
            }
        }
        if (!take(",") && !take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after initializer");
    if (scoped || uses_subject) {
        body.introduces_done = false;
        init.body = std::move(body);
    }
    return node(begin, std::move(init), {open, previous()}, open.begin);
}
} // namespace islang::parser
