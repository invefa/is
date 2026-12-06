#include "state.hpp"

namespace islang::parser {
Result<ParsentRef> Parser::parse_enum(std::size_t begin) {
    if (!take("{"))
        return expected("expected '{' after enum");
    const auto body_start = previous().begin;
    auto body = block(true, false, nullptr, false, MemberSyntax::enum_variants);
    if (!body)
        return body.error();
    if (!take("}"))
        return expected("expected '}' after enum variants");
    return node(begin, Enum{std::move(*body)}, {}, body_start);
}

Result<bool> Parser::enum_variant(Scope& body, bool exported) {
    auto label = binding_name();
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
    body.statements.emplace_back(Declaration{
        std::move(*label), region, exported, false, {}, binding_kind("region", at),
    });
    if (!take(",") && !take(";") && token.text != "}")
        return expected("expected ',' after enum variant");
    return true;
}
} // namespace islang::parser
