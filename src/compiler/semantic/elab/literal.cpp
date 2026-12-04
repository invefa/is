#include "elaborator.hpp"
#include "string/utf8.hpp"
#include <algorithm>
#include <charconv>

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
Result<CompentRef> Elaborator::elaborate_character(const parser::CharacterLiteral& literal,
                                                   Span span) {
    const auto text = std::string_view(literal.spelling).substr(1, literal.spelling.size() - 2);
    auto invalid = [&](std::string message) -> Result<CompentRef> {
        return Diag{DiagId::invalid_literal, span, std::move(message)};
    };
    char32_t character{};
    if (text.starts_with("\\u{") && text.ends_with('}')) {
        const auto digits = text.substr(3, text.size() - 4);
        std::uint32_t scalar{};
        const auto end = digits.data() + digits.size();
        const auto result = std::from_chars(digits.data(), end, scalar, 16);
        if (digits.size() > 6 || result.ec != std::errc{} || result.ptr != end ||
            scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff))
            return invalid("invalid Unicode scalar escape in character literal");
        character = scalar;
    } else if (text.size() == 2 && text.front() == '\\') {
        switch (text.back()) {
            case '0': character = U'\0'; break;
            case 'n': character = U'\n'; break;
            case 'r': character = U'\r'; break;
            case 't': character = U'\t'; break;
            case '\'': character = U'\''; break;
            case '"': character = U'"'; break;
            case '\\': character = U'\\'; break;
            default: return invalid("unknown character escape");
        }
    } else {
        const auto decoded = decode_utf8(text);
        if (!decoded || decoded->width != text.size())
            return invalid("character literal requires exactly one Unicode scalar value");
        character = decoded->value;
    }
    return ctx.intern_literal(Number{ValueType::character, character});
}

} // namespace islang
