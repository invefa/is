#include "state.hpp"

namespace islang::parser {
Result<ParsentRef> Parser::parse_container(std::size_t begin, bool space) {
    if (!take("{"))
        return expected("expected '{'");
    const auto body_start = previous().begin;
    auto body = block(true, !space, nullptr, false,
                      space ? MemberSyntax::ordinary : MemberSyntax::union_fields);
    if (!body)
        return body.error();
    if (!take("}"))
        return expected("expected '}'");
    if (space)
        return node(begin, Space{std::move(body).value()}, {}, body_start);
    return node(begin, Union{std::move(body).value()}, {}, body_start);
}
} // namespace islang::parser
