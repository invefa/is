#include "state.hpp"

namespace islang::parser {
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
    auto definition = std::move(body).value();
    for (auto& statement : definition.statements)
        if (auto* decl = std::get_if<Declaration>(&statement);
            decl && !decl->binding_operator && !decl->computed_name)
            decl->exported = true;
    return node(begin, Union{std::move(definition)}, {}, body_start);
}
} // namespace islang::parser
