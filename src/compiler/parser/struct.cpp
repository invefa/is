#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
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
} // namespace islang::parser
