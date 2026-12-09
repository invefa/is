#include "state.hpp"
#include <charconv>
#include <utility>

namespace islang::parser {
bool Parser::starts_control(std::string_view control) const {
    return token.text == "#" &&
           tokens[index + (tokens[index + 1].text == "[" ? 2 : 1)].text == control;
}

Status Parser::close_control(bool closed, bool assignment) {
    if (!assignment && !take(")"))
        return expected("expected ')' after control arguments");
    if (closed && !take("]"))
        return expected("expected ']' after compiler control");
    return std::monostate{};
}

Result<Name> Parser::parse_intrinsic() {
    const auto start = index;
    advance();
    const bool closed = take("[");
    advance(); // intrinsic
    if (!take("("))
        return expected("expected '(' after intrinsic");
    auto implementation = name();
    if (!implementation)
        return implementation.error();
    if (auto status = close_control(closed, false); !status)
        return status.error();
    if (auto status = control_line(closed, start); !status)
        return status.error();
    return implementation;
}

Status Parser::attach_intrinsic(ParsentRef target, Name implementation) {
    const auto& syntax = parsent[target].as;
    const auto* type = std::get_if<Type>(&syntax);
    const auto* fn = std::get_if<Fn>(&syntax);
    const auto operand = type ? std::optional{type->type} : fn ? fn->body : std::nullopt;
    auto* stub = operand ? std::get_if<Stub>(&parsent.nodes[static_cast<std::size_t>(*operand)].as) : nullptr;
    if (!stub || stub->implementation)
        return Diag{DiagId::invalid_operation, implementation.span,
                    "intrinsic control requires an unbound type or fn stub"};
    stub->implementation = std::move(implementation);
    return std::monostate{};
}

Status Parser::file_control(bool& has_sugars) {
    const auto start = index;
    advance();
    const bool closed = take("[");
    const auto directive = token;
    advance();
    const bool assignment = closed && take("=");
    if (!assignment && !take("("))
        return expected("expected '(' after compiler control");

    if (directive.text == "isprim") {
        if (controls.isprim)
            return Diag{DiagId::duplicate_binding, directive.span, "duplicate isprim control"};
        controls.restricted = true;
        if (take("scope") || take("script"))
            controls.isprim = FileMode::script;
        else if (take("space") || take("module"))
            controls.isprim = FileMode::module;
        else
            return expected("expected scope or space in isprim control");
        if (*controls.isprim == FileMode::script && !assignment && take(",")) {
            auto label = control_label();
            if (!label)
                return label.error();
            root_label = *label;
        }
    } else if (directive.text == "legacy_pattern") {
        if (controls.legacy_pattern)
            return Diag{DiagId::duplicate_binding, directive.span, "duplicate legacy_pattern control"};
        if (!take("true"))
            return expected("expected true to enable the legacy pattern keyword");
        controls.legacy_pattern = true;
    } else {
        if (!controls.restricted)
            return Diag{DiagId::invalid_operation, directive.span,
                        "sugar control requires isprim syntax"};
        if (has_sugars)
            return Diag{DiagId::duplicate_binding, directive.span, "duplicate sugar control"};
        has_sugars = true;
        if (!take("["))
            return expected("expected '[' to list enabled syntax sugar");
        while (token.text != "]") {
            auto sugar = find_sugar(token.text);
            if (!sugar)
                return expected("unknown syntax sugar '" + std::string(token.text) + "'");
            if (!controls.sugars.insert(*sugar).second)
                return expected("duplicate syntax sugar '" + std::string(token.text) + "'");
            advance();
            if (!take(","))
                break;
        }
        if (!take("]"))
            return expected("expected ']' after syntax sugar list");
    }
    if (auto status = close_control(closed, assignment); !status)
        return status;
    return control_line(closed, start);
}

Status Parser::control_line(bool closed, std::size_t start) const {
    if (closed)
        return std::monostate{};
    const auto line = tokens[start].line;
    if ((start > 0 && tokens[start - 1].line == line) || tokens[index - 1].line != line ||
        (token.kind != TokenKind::end && token.line == line))
        return Diag{DiagId::expected_token, tokens[start].span,
                    "open compiler control must occupy its own line; use '#[...]' inline"};
    return std::monostate{};
}

Result<LoopLimit> Parser::parse_loop_limit() {
    const auto start = index;
    advance();
    const bool closed = take("[");
    advance(); // comptime_loop_limit
    if (!take("("))
        return expected("expected '(' after comptime_loop_limit");
    std::size_t limit{};
    const auto digits = token.text;
    const auto [last, error] = std::from_chars(digits.data(), digits.data() + digits.size(), limit);
    if (error != std::errc{} || last != digits.data() + digits.size())
        return expected("expected a nonnegative decimal loop limit");
    advance();
    if (auto status = close_control(closed, false); !status)
        return status.error();
    if (auto status = control_line(closed, start); !status)
        return status.error();
    return LoopLimit{limit, {tokens[start].span.begin, end}};
}

Status Parser::allow_control() {
    const auto start = index;
    advance();
    const bool closed = take("[");
    advance(); // allow
    if (!take("(") || !take("unowned_region"))
        return expected("expected '(unowned_region)' after allow");
    if (auto status = close_control(closed, false); !status)
        return status;
    if (auto status = control_line(closed, start); !status)
        return status;
    allow_unowned_region = true;
    return std::monostate{};
}

Status Parser::export_control(Scope& body) {
    const auto control_index = index;
    const auto start = token.span.begin;
    advance();
    const bool closed = take("[");
    if (!take("export"))
        return expected("unknown compiler control");
    if (!take("("))
        return expected("expected '(' after export");
    auto abi = name();
    if (!abi)
        return abi.error();
    if (take(")")) {
        if (closed && !take("]"))
            return expected("expected ']' after export control");
        if (auto status = control_line(closed, control_index); !status)
            return status;
        const Span control{start, end};
        use_sugar(Sugar::export_shorthand, control);
        const auto fn_index = index + (token.text == "pub");
        if (tokens[fn_index].text != "fn" || !is_name(tokens[fn_index + 1]))
            return expected("expected a named fn after export ABI");
        const auto label = tokens[fn_index + 1];
        const auto first = body.statements.size();
        auto declaration = prefixed_statement(body, false, false, false, {});
        if (!declaration)
            return declaration.error();
        const auto* binding = body.statements.size() == first + 1
            ? std::get_if<Declaration>(&body.statements[first]) : nullptr;
        if (!binding || !binding->label || binding->label->text != label.text)
            return Diag{DiagId::invalid_operation, control,
                        "export shorthand requires a file-scope fn binding"};
        // Insert the same export record immediately after the name binding.
        const Span implicit{label.span.end, label.span.end};
        const auto target = node(implicit.begin, Name{std::string(label.text), implicit});
        parsent.nodes[static_cast<std::size_t>(target)].span = implicit;
        const auto symbol = node(implicit.begin, StringLiteral{"\"" + std::string(label.text) + "\""});
        parsent.nodes[static_cast<std::size_t>(symbol)].span = implicit;
        body.statements.emplace_back(Export{std::move(*abi), target, symbol, control, true});
        return std::monostate{};
    }
    if (!take(","))
        return expected("expected ',' after export ABI");
    auto target = expression(1, true, false);
    if (!target)
        return target.error();
    if (!take(","))
        return expected("expected ',' after export target");
    if (token.kind != TokenKind::string)
        return expected("expected an external symbol string");
    const auto symbol_begin = token.span.begin;
    std::string spelling(token.text);
    advance();
    auto symbol = node(symbol_begin, StringLiteral{std::move(spelling)});
    if (auto status = close_control(closed, false); !status)
        return status.error();
    if (auto status = control_line(closed, control_index); !status)
        return status.error();
    body.statements.emplace_back(Export{std::move(*abi), *target, symbol, {start, end}});
    take(";");
    return std::monostate{};
}
} // namespace islang::parser
