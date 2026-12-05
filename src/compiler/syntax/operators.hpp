#pragma once
#include <string_view>

namespace islang::parser {
constexpr std::string_view closing_delimiter(std::string_view opening) {
    if (opening == "(") return ")";
    if (opening == "[") return "]";
    if (opening == "{") return "}";
    return {};
}

constexpr bool is_closing_delimiter(std::string_view spelling) {
    return spelling == ")" || spelling == "]" || spelling == "}";
}

inline int binary_precedence(std::string_view op) {
    if (op == "||") return 1;
    if (op == "&&") return 2;
    if (op == "|") return 3;
    if (op == "xor") return 4;
    if (op == "&") return 5;
    if (op == "==" || op == "!=") return 6;
    if (op == "<" || op == ">" || op == "<=" || op == ">=") return 7;
    if (op == "<<" || op == ">>") return 8;
    if (op == "+" || op == "-") return 9;
    if (op == "*" || op == "/" || op == "%") return 10;
    return 0;
}
} // namespace islang::parser
