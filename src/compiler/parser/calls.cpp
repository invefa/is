#include "state.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::parse_call(ParsentRef callee, std::size_t begin,
                              std::optional<ParsentRef> first,
                              std::vector<Span> operators) {
    std::vector<ParsentRef> arguments;
    if (first)
        arguments.push_back(*first);
    if (take("(")) {
        operators.push_back(previous());
        if (token.text != ")") {
            for (;;) {
                auto arg = expression();
                if (!arg)
                    return arg.error();
                arguments.push_back(*arg);
                if (take(";")) {
                    const auto boundary = previous();
                    use_sugar(Sugar::argument_groups, boundary);
                    operators.push_back(boundary);
                    callee = node(begin, Call{callee, std::move(arguments)}, std::move(operators));
                    arguments.clear();
                    operators = {boundary};
                } else if (!take(",")) {
                    break;
                }
            }
        }
        if (!take(")"))
            return expected("expected ')'");
        operators.push_back(previous());
    }
    return node(begin, Call{callee, std::move(arguments)}, std::move(operators));
}

Result<ParsentRef> Parser::parse_call_sugar(ParsentRef first, std::size_t begin) {
    const bool wrapper = token.text == "->";
    const auto op = token.span;
    use_sugar(wrapper ? Sugar::wrapper_call : Sugar::reversed_form_call, op);
    advance();
    auto callee = token.text == "(" ? primary(false) : path();
    if (!callee)
        return callee.error();
    if (wrapper)
        return parse_call(*callee, begin, first, {op});
    if (token.text == "<") {
        if (auto application = try_form_application(*callee, begin, first, {op}))
            return *application;
    }
    return node(begin, FormApplication{*callee, {first}}, {op});
}
} // namespace islang::parser
