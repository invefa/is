#include "state.hpp"
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::select_space(ParsentRef base, Span op) {
    SpaceSelection selection{base, {}};
    if (take("*")) {
        use_sugar(Sugar::wildcard_selection, previous());
        selection.items.push_back({{}, {}, previous()});
    } else {
        advance(); // Opening brace.
        while (token.text != "}") {
            auto span = token.span;
            if (take("*")) {
                selection.items.push_back({{}, {}, span});
            } else {
                auto item = name();
                if (!item)
                    return item.error();
                std::optional<Name> alias;
                if (take("as")) {
                    auto label = binding_name();
                    if (!label)
                        return label.error();
                    alias = std::move(*label);
                }
                selection.items.push_back({std::move(*item), std::move(alias), span});
            }
            if (!take(","))
                break;
        }
        if (!take("}"))
            return expected("expected '}' after space selection");
    }
    return node(parsent[base].span.begin, std::move(selection), {op});
}

Result<ParsentRef> Parser::qualify(ParsentRef base) {
    const auto begin = parsent[base].span.begin;
    Path form{base, {}};
    std::vector<Span> operators;
    do {
        auto op = previous();
        if (token.text == "{" || token.text == "*") {
            if (!form.names.empty())
                base = node(begin, std::move(form), std::move(operators));
            return select_space(base, op);
        }
        operators.push_back(op);
        auto label = name();
        if (!label)
            return label.error();
        form.names.push_back(std::move(*label));
    } while (take("::"));
    return node(begin, std::move(form), std::move(operators));
}

Result<ParsentRef> Parser::path(bool builtin) {
    auto begin = builtin ? previous().begin : token.span.begin;
    auto label = name();
    if (!label)
        return label.error();
    auto spelling = std::move(label).value();
    spelling.builtin = builtin;
    auto ref = node(begin, std::move(spelling));

    // The atomic operand of @ and @: includes its qualified name.
    if (take("::"))
        return qualify(ref);
    return ref;
}

Result<ParsentRef> Parser::parse_mod(std::size_t begin) {
    Mod module;
    if (token.kind == TokenKind::string) {
        module.string_path = std::string(token.text.substr(1, token.text.size() - 2));
        module.string_span = token.span;
        advance();
    } else {
        do {
            auto segment = name();
            if (!segment)
                return segment.error();
            module.path.push_back(std::move(*segment));
            if (token.text != "::" || tokens[index + 1].kind != TokenKind::word)
                break;
            advance();
        } while (true);
    }
    return node(begin, std::move(module));
}

Result<std::optional<Name>> Parser::referenced_name(ParsentRef ref) const {
    const auto& syntax = parsent[ref].as;
    if (auto name = std::get_if<Name>(&syntax))
        return std::optional{*name};
    if (auto path = std::get_if<Path>(&syntax))
        return std::optional{path->names.back()};
    if (auto module = std::get_if<Mod>(&syntax)) {
        if (!module->path.empty())
            return std::optional{module->path.back()};
        const auto path = std::string_view(*module->string_path);
        const auto separator = path.find_last_of("/\\");
        const auto offset = separator == std::string_view::npos ? 0 : separator + 1;
        auto stem = path.substr(offset);
        if (stem.ends_with(".is"))
            stem.remove_suffix(3);
        const auto begin = module->string_span->begin + 1 + offset;
        const auto span = Span{begin, begin + stem.size()};
        auto input = lex(stem);
        if (!input || input->size() != 2 || !is_name(input->front()) ||
            input->front().span.begin != 0 || input->front().span.end != stem.size() || stem == "_")
            return Diag{DiagId::invalid_module, span.begin == span.end ? *module->string_span : span,
                        "module filename cannot supply a binding name; write 'use name = mod ...'"};
        return std::optional{Name{std::string(stem), span}};
    }
    return std::optional<Name>{};
}
} // namespace islang::parser
