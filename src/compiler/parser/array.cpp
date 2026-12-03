#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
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
} // namespace islang::parser
