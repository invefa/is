#include "elaborator.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::elaborate_literal(const parser::Literal& literal, Span span,
                                                 std::optional<CompentRef> expected) {
    if (auto truth = std::get_if<bool>(&literal.value))
        return Compctx::boolean(*truth);

    auto inferred = expected ? ctx.basetype_kind(*expected) : ValueType::unavailable;
    auto type = literal.suffix.value_or(is_number(inferred) ? inferred :
                                        literal.real ? ValueType::f64 : ValueType::i32);
    auto text = std::get<std::string>(literal.value);
    std::erase(text, '_');
    if (auto value = parse_number(text, type))
        return ctx.intern_literal(*value);
    return Diag{DiagId::invalid_literal, span, "invalid " + std::string(number_name(type)) + " literal"};
}

Result<CompentRef> Elaborator::elaborate_string(const parser::StringLiteral& literal, Span span) {
    std::string text;
    for (std::size_t i = 1; i + 1 < literal.spelling.size(); ++i) {
        auto c = literal.spelling[i];
        if (c == '\\') {
            switch (literal.spelling[++i]) {
                case 'n':
                    c = '\n';
                    break;
                case 'r':
                    c = '\r';
                    break;
                case 't':
                    c = '\t';
                    break;
                case '"':
                    c = '"';
                    break;
                case '\\':
                    c = '\\';
                    break;
                default:
                    return Diag{DiagId::invalid_literal,
                                {span.begin + i - 1, span.begin + i + 1},
                                "unknown string escape"};
            }
        }
        text.push_back(c);
    }
    return ctx.intern_literal(std::move(text));
}
} // namespace islang
