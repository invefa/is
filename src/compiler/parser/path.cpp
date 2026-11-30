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
                    auto label = name();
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

std::optional<Name> Parser::referenced_name(ParsentRef ref) const {
    const auto& syntax = parsent[ref].as;
    if (auto name = std::get_if<Name>(&syntax))
        return *name;
    if (auto path = std::get_if<Path>(&syntax))
        return path->names.back();
    if (auto module = std::get_if<Mod>(&syntax); module && !module->path.empty())
        return module->path.back();
    return {};
}
} // namespace islang::parser
