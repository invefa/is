#include "state.hpp"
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

Status Parser::file_control(bool& has_sugars) {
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
        if (take("script"))
            controls.isprim = FileMode::script;
        else if (take("module"))
            controls.isprim = FileMode::module;
        else
            return expected("expected script or module in isprim control");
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
    return close_control(closed, assignment);
}

Status Parser::export_control(Scope& body) {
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
        const Span control{start, end};
        use_sugar(Sugar::export_shorthand, control);
        const auto fn_index = index + (token.text == "pub");
        if (tokens[fn_index].text != "fn" || !is_name(tokens[fn_index + 1]))
            return expected("expected a named fn after export ABI");
        const auto label = tokens[fn_index + 1];
        const auto first = body.statements.size();
        auto declaration = statement_contents(body, false, false, false);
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
    body.statements.emplace_back(Export{std::move(*abi), *target, symbol, {start, end}});
    take(";");
    return std::monostate{};
}
} // namespace islang::parser
