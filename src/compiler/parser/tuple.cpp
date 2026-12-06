#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<TuplePart> Parser::tuple_part() {
    std::optional<Name> label;
    if (is_name(token) && tokens[index + 1].text == ":") {
        auto parsed = binding_name();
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

} // namespace islang::parser
