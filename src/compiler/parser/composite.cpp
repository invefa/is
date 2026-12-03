#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<TuplePart> Parser::tuple_part() {
    std::optional<Name> label;
    if (is_name(token) && tokens[index + 1].text == ":") {
        auto parsed = name();
        if (!parsed)
            return parsed.error();
        label = std::move(parsed).value();
        advance();
    }
    auto operand = expression();
    if (!operand)
        return operand.error();
    return TuplePart{std::move(label), *operand};
}

Result<ParsentRef> Parser::parse_container(std::size_t begin, bool space) {
    if (!take("{"))
        return expected("expected '{'");
    const auto body_start = previous().begin;
    auto body = block(true, !space);
    if (!body)
        return body.error();
    if (!take("}"))
        return expected("expected '}'");
    if (space)
        return node(begin, Space{std::move(body).value()}, {}, body_start);
    return node(begin, Union{std::move(body).value()}, {}, body_start);
}

Result<ParsentRef> Parser::parse_struct(std::size_t begin) {
    if (!take("{"))
        return expected("expected '{'");
    const auto body_start = previous().begin;
    auto members = block(true, true);
    if (!members)
        return members.error();
    if (!take("}"))
        return expected("expected '}'");
    return node(begin, Struct{std::move(members).value()}, {}, body_start);
}

Result<ParsentRef> Parser::parse_enum(std::size_t begin) {
    if (!take("{"))
        return expected("expected '{' after enum");
    const auto body_start = previous().begin;
    Enum form;
    while (token.text != "}") {
        if (starts_binding()) {
            auto declared = statement(form.body, true, false);
            if (!declared)
                return declared.error();
            if (form.body.tail)
                return expected("expected enum variant declaration");
            continue;
        }
        auto label = name();
        if (!label)
            return label.error();
        const auto at = label->span.end;
        use_sugar(Sugar::enum_variant_declaration, label->span);
        ParsentRef payload;
        if (token.text == "(") {
            auto type = primary();
            if (!type)
                return type.error();
            payload = *type;
        } else {
            payload = node(at, Group{});
        }
        auto region = node(at, Let{false, payload, {}});
        form.body.statements.emplace_back(Declaration{
            std::move(*label), region, false, false, {}, binding_kind("region", at),
        });
        if (!take(","))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after enum variants");
    return node(begin, std::move(form), {}, body_start);
}

ParsentRef Parser::implicit_subject(std::size_t at) {
    auto ref = ParsentRef{parsent.nodes.size()};
    parsent.nodes.push_back({{at, at}, Name{"_", {at, at}}});
    return ref;
}

Result<ParsentRef> Parser::parse_subscript(ParsentRef base, std::size_t begin, Span open,
                                    std::optional<Span> reversal) {
    if (take("]")) {
        if (reversal)
            return Diag{DiagId::expected_token, *reversal, "expected indices after '^['"};
        return node(begin, Slice{base, {}, {}, false}, {open, previous()});
    }

    std::optional<ParsentRef> lower;
    if (token.text != "..") {
        auto index = expression();
        if (!index)
            return index.error();
        lower = *index;
    }
    if (take("..")) {
        if (reversal)
            return Diag{DiagId::expected_token, *reversal, "cannot reverse slice bounds"};
        auto range = previous();
        if (!lower)
            use_sugar(Sugar::slice_start_omission, range);
        std::optional<ParsentRef> upper;
        if (token.text != "]") {
            auto index = expression();
            if (!index)
                return index.error();
            upper = *index;
        }
        if (!take("]"))
            return expected("expected ']' after slice bounds");
        return node(begin, Slice{base, lower, upper, true}, {open, range, previous()});
    }

    std::vector<ParsentRef> indices{*lower};
    std::vector<Span> separators{open};
    while (take(";")) {
        use_sugar(Sugar::array_groups, previous());
        separators.push_back(previous());
        auto index = expression();
        if (!index)
            return index.error();
        indices.push_back(*index);
    }
    if (token.text == ",")
        return expected("use ';' or successive brackets for multiple array dimensions or indices");
    if (!take("]"))
        return expected("expected ']'");
    if (reversal)
        std::ranges::reverse(indices);
    auto result = base;
    for (std::size_t i = 0; i < indices.size(); ++i) {
        std::vector<Span> operators{separators[i]};
        if (i == 0 && reversal)
            operators.push_back(*reversal);
        if (i + 1 == indices.size())
            operators.push_back(previous());
        auto span = Span{begin, reversal || i + 1 == indices.size() ?
            end : parsent[indices[i]].span.end};
        result = ParsentRef{parsent.nodes.size()};
        parsent.nodes.push_back({span, Subscript{base, indices[i]}, std::move(operators)});
        base = result;
    }
    return result;
}

bool Parser::starts_binding() const {
    if (token.text == "use" || token.text == "pub")
        return true;
    if (token.kind == TokenKind::end)
        return false;
    auto word = tokens[index + 1].kind == TokenKind::word;
    if (token.text == "let") {
        const auto start = index + (tokens[index + 1].text == "mut" ? 2 : 1);
        return tokens[start].text != ":" && tokens[start].text != "=";
    }
    return word && (token.text == "fn" || token.text == "form" ||
                    token.text == "struct" || token.text == "enum" || token.text == "union" ||
                    token.text == "space" || (token.text == "type" && tokens[index + 2].text == "=") ||
                    (token.text == "const" && tokens[index + 2].text == "="));
}

Result<ParsentRef> Parser::parse_initializer(ParsentRef type, std::size_t begin, Span open) {
    bool uses_subject = false;
    auto enclosing = constructor_subject_used;
    constructor_subject_used = &uses_subject;
    auto result = initializer(type, begin, open, uses_subject);
    constructor_subject_used = enclosing;
    return result;
}

Result<ParsentRef> Parser::initializer(ParsentRef type, std::size_t begin, Span open,
                               const bool& uses_subject) {
    StructInit init{type, {}};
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
