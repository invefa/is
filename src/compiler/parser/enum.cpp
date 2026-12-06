#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::parse_enum(std::size_t begin) {
    if (!take("{"))
        return expected("expected '{' after enum");
    const auto body_start = previous().begin;
    Enum form;
    while (token.text != "}") {
        if (take(",") || take(";"))
            continue;
        if (starts_binding()) {
            auto declared = statement(form.body, true, false);
            if (!declared)
                return declared.error();
            if (form.body.tail)
                return expected("expected enum variant declaration");
            continue;
        }
        auto label = name();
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
        form.body.statements.emplace_back(Declaration{
            std::move(*label), region, true, false, {}, binding_kind("region", at),
        });
        if (!take(",") && !take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after enum variants");
    return node(begin, std::move(form), {}, body_start);
}
} // namespace islang::parser
