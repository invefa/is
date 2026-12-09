#include "state.hpp"
#include "compiler/semantic/kind.hpp"
#include "compiler/syntax/operators.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::primary(bool allow_struct_init) {
    auto begin = token.span.begin;
    if (starts_control("intrinsic")) {
        auto implementation = parse_intrinsic();
        if (!implementation)
            return implementation.error();
        auto target = primary(allow_struct_init);
        if (!target)
            return target.error();
        if (auto status = attach_intrinsic(*target, std::move(*implementation)); !status)
            return status.error();
        return target;
    }
    if (starts_control("comptime_loop_limit")) {
        auto limit = parse_loop_limit();
        if (!limit)
            return limit.error();
        if (token.text != "while" && token.text != "loop")
            return expected("expected while or loop after comptime_loop_limit");
        auto previous = std::exchange(loop_limit, *limit);
        auto result = primary(allow_struct_init);
        loop_limit = previous;
        return result;
    }
    if (token.text == "$") {
        if (tokens[index + 1].text == "{")
            return lexical_input();
        const auto marker = token.span;
        advance();
        if (token.kind == TokenKind::end || token.kind == TokenKind::invalid)
            return expected("expected a token after '$'");
        LexicalToken quoted{{token.kind, std::string(token.text), token.span, token.line}};
        const auto quoted_span = token.span;
        advance();
        return node(begin, std::move(quoted), {marker, quoted_span});
    }
    if (take("|"))
        return bar_list(previous());
    if (take(".")) {
        auto op = previous();
        use_sugar(Sugar::implicit_subject, op);
        return dot(implicit_subject(begin), begin, op);
    }
    const auto& next = token.kind == TokenKind::end ? token : tokens[index + 1];
    const bool reversed = is_postfix(token.text) && next.text == "^" &&
                          token.span.end == next.span.begin;
    const bool negative_literal = token.text == "-" &&
        (next.kind == TokenKind::digits || next.kind == TokenKind::real);
    if (reversed || (is_prefix(token.text) && !negative_literal)) {
        auto op = token;
        advance();
        std::vector<Span> operators{op.span};
        if (reversed) {
            use_sugar(Sugar::operator_reversal, token.span);
            operators.push_back(token.span);
            advance();
        }
        const bool writable_address = take_address_mut(op, operators);
        auto operand = postfix(allow_struct_init);
        if (!operand)
            return operand.error();
        return apply_unary(op, *operand, begin, !reversed, std::move(operators), writable_address);
    }
    if (token.text == "<") {
        const auto close = angle_closes[index];
        if (!close)
            return expected("expected '>' after pack");
        const auto outer_end = std::exchange(angle_end, close);
        advance();
        Tuple pack{{}, true};
        while (index < *close) {
            auto part = tuple_part();
            if (!part) {
                angle_end = outer_end;
                return part.error();
            }
            pack.parts.push_back(std::move(*part));
            if (!take(","))
                break;
        }
        angle_end = outer_end;
        if (index != *close || !take(">"))
            return expected("expected '>' after pack");
        return node(begin, std::move(pack));
    }
    if (take("match"))
        return parse_match(begin, previous());
    if (entity_constructor(token.text) || is_patt_keyword(token.text)) {
        auto keyword = token;
        advance();
        if (token.text != "<" ||
            (is_patt_keyword(keyword.text) && keyword.span.end != token.span.begin))
            return parse_constructor(keyword, nullptr, allow_struct_init);
        use_sugar(Sugar::anonymous_constructor_form, keyword.span);
        auto parameters = form_parameters(true);
        if (!parameters)
            return parameters.error();
        auto body = parse_constructor(keyword, nullptr, allow_struct_init);
        if (!body)
            return body.error();
        return nest_form(begin, std::move(*parameters), {}, *body);
    }
    if (take("true"))
        return node(begin, Literal{true});
    if (take("false"))
        return node(begin, Literal{false});
    if (take("if"))
        return parse_control(begin, false);
    if (take("while"))
        return parse_control(begin, true);
    if (take("loop")) {
        auto keyword = previous();
        std::optional<ParsentRef> label;
        if (starts_control_label()) {
            auto marker = control_label();
            if (!marker)
                return marker.error();
            label = *marker;
        }
        if (token.text != "{" && token.text != "(")
            return expected("expected '{' or '(' after loop");
        auto body = primary();
        if (!body)
            return body.error();
        return node(begin, While{{}, *body, {}, false, label, loop_limit}, {keyword});
    }
    if (take("return"))
        return parse_exit(begin, ExitKind::return_);
    if (take("done"))
        return parse_exit(begin, ExitKind::done);
    if (take("break"))
        return parse_exit(begin, ExitKind::break_);
    if (take("continue"))
        return parse_exit(begin, ExitKind::continue_);
    if (token.text == "use") {
        Scope operand;
        auto parsed = statement(operand, true, false, true);
        if (!parsed)
            return parsed.error();
        if (!operand.tail) {
            auto declaration = operand.statements.empty() ? nullptr :
                std::get_if<Declaration>(&operand.statements.back());
            if (!declaration || declaration->binding_operator || declaration->constraint)
                return expected("expected 'as' or 'in' in binding expression");
        }
        return postposed_operand(operand);
    }
    if (take("mod"))
        return parse_mod(begin);
    if (take("form"))
        return parse_form(begin, nullptr, take("!") ? std::optional{previous()} : std::nullopt);
    if (exit_label_boundary != boundary() && labeled_block()) {
        auto marker = control_label();
        if (!marker)
            return marker.error();
        return scope_block(begin, *marker);
    }
    if (take("@")) {
        std::vector<Span> operators{previous()};
        if (take("_")) {
            const auto placeholder = previous();
            if (exit_label_boundary != boundary() && placeholder.end < token.span.begin &&
                (is_name(token) || token.text == "(")) {
                auto operand = postfix(false);
                if (!operand)
                    return operand.error();
                return node(begin, RedirectScope{*operand}, std::move(operators));
            }
            auto empty = node(placeholder.begin, Name{"_", placeholder});
            parsent.nodes.back().span = placeholder;
            return node(begin, Retain{empty, false}, std::move(operators));
        }
        bool resolve = take(":");
        if (resolve) {
            const auto colon = previous();
            if (operators.front().end == colon.begin)
                operators.front().end = colon.end;
            else
                operators.push_back(colon);
        }
        auto target  = primary();
        if (!target)
            return target.error();
        return node(begin, Retain{*target, resolve}, std::move(operators));
    }
    if (token.text == "let") {
        const auto offset = tokens[index + 1].text == "mut" ? 2 : 1;
        if (tokens[index + offset].text == ":" || tokens[index + offset].text == "=") {
            advance();
            return region_form(begin);
        }
        Scope operand;
        auto parsed = statement(operand, true, false, true);
        if (!parsed)
            return parsed.error();
        return postposed_operand(operand);
    }
    if (take("(")) {
        auto open = previous();
        Group group;
        if (!take(")")) {
            auto first = tuple_part();
            if (!first)
                return first.error();
            bool more = take(",");
            if (first->name || more) {
                Tuple tuple{{std::move(first).value()}};
                while (more && token.text != ")") {
                    auto part = tuple_part();
                    if (!part)
                        return part.error();
                    tuple.parts.push_back(std::move(part).value());
                    more = take(",");
                }
                if (!take(")"))
                    return expected("expected ')'");
                return node(begin, std::move(tuple), {open, previous()});
            }
            group.inner = first->operand;
            if (!take(")"))
                return expected("expected ')'");
        }
        return node(begin, group, {open, previous()});
    }
    if (take("const"))
        return parse_const(begin, allow_struct_init);
    if (take("[")) {
        auto open = previous();
        ArrayInit init;
        while (token.text != "]") {
            const auto saved = std::exchange(requirement_boundary, boundary());
            auto element = expression();
            requirement_boundary = saved;
            if (!element)
                return element.error();
            const bool colon = take(":");
            if (colon || take("=>")) {
                if (colon)
                    use_sugar(Sugar::array_initializer_colon, previous());
                auto value = function_operand();
                if (!value)
                    return value.error();
                init.elements.push_back({*value, *element, colon});
            } else {
                init.elements.push_back({*element, {}});
            }
            if (!take(","))
                break;
        }
        if (!take("]"))
            return expected("expected ',' or ']' after array element");
        return node(begin, std::move(init), {open, previous()});
    }
    if (token.text == "{")
        return scope_block(begin);
    if (token.kind == TokenKind::string) {
        std::string text(token.text);
        advance();
        return node(begin, StringLiteral{std::move(text)});
    }
    if (token.kind == TokenKind::character) {
        std::string text(token.text);
        advance();
        return node(begin, CharacterLiteral{std::move(text)});
    }
    bool negative = take("-");
    if (negative || token.kind == TokenKind::digits || token.kind == TokenKind::real) {
        const bool real = token.kind == TokenKind::real;
        if (!real && token.kind != TokenKind::digits)
            return expected("expected numeric literal");
        if (auto separator = token.text.find('_'); separator != std::string_view::npos) {
            auto start = token.span.begin + separator;
            use_sugar(Sugar::numeric_separator, {start, start + 1});
        }
        std::string spelling  = negative ? "-" : "";
        spelling             += token.text;
        advance();
        std::optional<ValueType> suffix;
        if (token.span.begin == end && token.kind == TokenKind::word) {
            for (auto type : numeric_types) {
                if (take(number_name(type))) {
                    suffix = type;
                    break;
                }
            }
        }
        return node(begin, Literal{std::move(spelling), suffix, real});
    }
    const bool builtin = take("::");
    if (!builtin && !is_name(token))
        return expected("expected expression");
    if (concept_subject && !constructor_subject_used && !builtin && token.text == "_" &&
        tokens[index + 1].text != "::")
        *concept_subject = true;
    return path(builtin);
}

Result<ParsentRef> Parser::bar_list(Span open) {
    BarList list;
    do {
        const auto outer = std::exchange(bar_boundary, boundary());
        const auto requirement = std::exchange(requirement_boundary, std::nullopt);
        auto item = expression(1, true, false);
        requirement_boundary = requirement;
        bar_boundary = outer;
        if (!item)
            return item.error();
        list.operands.push_back(*item);
    } while (take(","));
    if (!take("|"))
        return expected("expected ',' or '|' after list operand");
    return node(open.begin, std::move(list), {open, previous()});
}

std::optional<ParsentRef> Parser::category_constraint(bool before_form_body, bool inside_pattern) {
    if (token.kind != TokenKind::word)
        return {};
    const auto kind = is_patt_keyword(token.text) ? std::optional{Kind::pattern} : keyword_kind(token.text);
    if (!kind)
        return {};
    const auto& next = tokens[index + 1];
    if (*kind == Kind::pattern && next.text == "|" && !inside_pattern)
        return {};
    constexpr std::string_view delimiters[]{"=", "=>", "<=>", ",", ";", ")", "]", "}", ">", "as", "|", "..."};
    bool bare = next.kind == TokenKind::end || std::ranges::find(delimiters, next.text) != std::end(delimiters);
    const auto body_open = !before_form_body ? std::nullopt :
        next.text == "{" ? std::optional{index + 1} : labeled_block_open(1);
    if (body_open) {
        // A braced expression followed by an arrow can be the result constraint.
        // Otherwise the braces can start the form body.
        const auto close = group_closes[*body_open];
        const auto following = close ? tokens[close + 1].text : std::string_view{};
        bare = following != "=>" && following != "|" && following != "::" &&
               following != "[" && following != "." && following != "(" && following != "*" &&
               following != "!" && following != "<" && following != "^" && following != "->";
    }
    if (!bare)
        return {};
    auto begin = token.span.begin;
    advance();
    return node(begin, KindKeyword{*kind});
}

Result<ParsentRef> Parser::constraint_operand(bool before_form_body) {
    if (auto category = category_constraint(before_form_body))
        return *category;
    const auto prior = std::exchange(pattern_form_result,
        before_form_body ? std::optional{boundary()} : std::nullopt);
    auto result = type_operand();
    pattern_form_result = prior;
    return result;
}

Result<ParsentRef> Parser::type_operand() {
    const auto begin = token.span.begin;
    auto type = postfix(false);
    while (type && !closes_bar_list() && take("|")) {
        auto separator = previous();
        auto next = postfix(false);
        if (!next)
            return next.error();
        type = node(begin, Binary{"|", separator, *type, *next}, {separator});
    }
    return type;
}

Result<ParsentRef> Parser::postfix(bool allow_struct_init) {
    auto begin = token.span.begin;
    std::optional<Span> mutable_target;
    if (take("mut"))
        mutable_target = previous();
    auto lhs   = primary(allow_struct_init);
    if (!lhs)
        return lhs.error();
    for (;;) {
        if (exit_value_follows())
            break;
        if (take("::")) {
            auto selected = qualify(*lhs);
            if (!selected)
                return selected.error();
            lhs = *selected;
        } else if (take(".")) {
            lhs = dot(*lhs, begin, previous());
            if (!lhs)
                return lhs.error();
        } else if (token.text == "!" && tokens[index + 1].text == "<" &&
                   token.span.end == tokens[index + 1].span.begin && angle_closes[index + 1]) {
            const auto marker = token;
            advance();
            auto application = try_form_application(*lhs, begin, {}, {marker.span}, true);
            if (!application)
                return expected("expected form arguments after '!'");
            lhs = *application;
        } else if (token.text == "!" || is_update(token.text)) {
            auto op = token;
            advance();
            lhs = apply_unary(op, *lhs, begin, false, {op.span});
        } else if (token.text == "<") {
            auto application = try_form_application(*lhs, begin);
            if (!application)
                break;
            lhs = *application;
        } else if (token.text == "(") {
            lhs = parse_call(*lhs, begin);
            if (!lhs)
                return lhs.error();
        } else if (token.text == "^" && tokens[index + 1].text == "[") {
            auto reversal = token.span;
            use_sugar(Sugar::array_reversal, reversal);
            advance();
            auto open = token.span;
            advance();
            lhs = parse_subscript(*lhs, begin, open, reversal);
            if (!lhs)
                return lhs.error();
        } else if (token.text == "^" && is_prefix(tokens[index + 1].text)) {
            auto marker = token.span;
            use_sugar(Sugar::operator_reversal, marker);
            advance();
            auto op = token;
            advance();
            std::vector<Span> operators{marker, op.span};
            const bool writable_address = take_address_mut(op, operators);
            lhs = apply_unary(op, *lhs, begin, true, std::move(operators), writable_address);
        } else if (token.text == "->" || token.text == "^") {
            lhs = parse_call_sugar(*lhs, begin);
            if (!lhs)
                return lhs.error();
        } else if (allow_struct_init && take("{")) {
            lhs = parse_braced_init(*lhs, begin, previous());
            if (!lhs)
                return lhs.error();
        } else if ((token.text == "*" && token.span.begin == end && pointer_suffix()) ||
                   (token.text == "mut" && tokens[index + 1].text == "*")) {
            const auto result_mut = take("mut") ? std::optional{previous()} : std::nullopt;
            const auto star = token.span;
            advance();
            if (mutable_target)
                lhs = node(begin, MutableTarget{*lhs}, {*mutable_target});
            lhs = make_pointer(*lhs, begin, {star});
            mutable_target.reset();
            if (result_mut)
                lhs = node(begin, MutableTarget{*lhs}, {*result_mut});
        } else if (take("[")) {
            lhs = parse_subscript(*lhs, begin, previous());
            if (!lhs)
                return lhs.error();
        } else if (starts_external(*lhs)) {
            lhs = external_application(*lhs, begin);
            if (!lhs)
                return lhs.error();
        } else
            break;
    }
    if (mutable_target)
        return node(begin, MutableTarget{*lhs}, {*mutable_target});
    return lhs;
}

Result<ParsentRef> Parser::expression(int minimum, bool allow_struct_init,
                              bool allow_assignment) {
    auto begin = token.span.begin;
    auto lhs   = postfix(allow_struct_init);
    if (!lhs)
        return lhs.error();
    while (index != angle_end && !closes_bar_list() && !exit_value_follows()) {
        auto op = statement_operator();
        if (op.text == "&" && concept_link_boundary == boundary())
            break;
        bool greater_equal = op.text == ">" && tokens[index + 1].text == "=" &&
                             op.span.end == tokens[index + 1].span.begin;
        if (greater_equal) {
            op.text = ">=";
            op.span.end = tokens[index + 1].span.end;
        }
        if (binary_precedence(op.text) < minimum)
            break;
        advance();
        while (end < op.span.end)
            advance();
        auto rhs = expression(binary_precedence(op.text) + 1, allow_struct_init);
        if (!rhs)
            return rhs.error();
        lhs = node(begin, Binary{std::string(op.text), op.span, *lhs, *rhs}, {op.span});
    }
    auto op = statement_operator();
    if (minimum == 1 && index != angle_end && op.text == "=")
        if (const auto* pattern = std::get_if<PattExpression>(&parsent[*lhs].as)) {
            const auto term = pattern->term;
            const auto marker = parsent[*lhs].operators.front();
            advance();
            auto subject = expression(1, allow_struct_init);
            if (!subject)
                return subject.error();
            return node(begin, PattApplication{term, *subject}, {marker, op.span});
        }
    if (minimum == 1 && index != angle_end && allow_assignment && assignment(op.text)) {
        auto assign = parse_assignment(*lhs, op, allow_struct_init);
        if (!assign)
            return assign.error();
        auto span = assign->location;
        return node(begin, std::move(assign).value(), {span});
    }
    if (minimum == 1 && index != angle_end && requirement_boundary != boundary() && take("=>")) {
        const auto arrow = previous();
        use_sugar(Sugar::fn_expression_body, arrow);
        auto body = function_operand();
        if (!body)
            return body.error();
        return node(begin, FnFromProto{*lhs, *body}, {arrow}, arrow.begin);
    }
    return lhs;
}

bool Parser::take_address_mut(Token op, std::vector<Span>& operators) {
    if (op.text != "&" || !take("mut"))
        return false;
    operators.push_back(previous());
    return true;
}

ParsentRef Parser::apply_unary(Token op, ParsentRef operand, std::size_t begin, bool prefix,
                               std::vector<Span> operators, bool writable_address) {
    if (is_update(op.text))
        return node(begin, Update{operand, op.text == "++", prefix}, std::move(operators));
    if (op.text == "!")
        return prefix ? node(begin, LogicalNot{operand}, std::move(operators))
                      : node(begin, Solve{operand}, std::move(operators));
    if (op.text == "*" && !prefix)
        return make_pointer(operand, begin, std::move(operators));
    if (op.text == "*" || op.text == "&")
        return node(begin, Indirect{operand, op.text == "&", writable_address}, std::move(operators));
    return node(begin, Unary{operand, std::string(op.text)}, std::move(operators));
}

bool Parser::is_update(std::string_view op) {
    return op == "++" || op == "--";
}

bool Parser::is_prefix(std::string_view op) {
    return op == "!" || op == "*" || op == "&" || op == "+" || op == "-" ||
           op == "~" || is_update(op);
}

bool Parser::is_postfix(std::string_view op) {
    return op == "!" || op == "*" || is_update(op);
}

Token Parser::statement_operator() const {
    auto op = token;
    if (op.text == ">" && tokens[index + 1].text == ">" &&
        op.span.end == tokens[index + 1].span.begin) {
        op.text = ">>";
        op.span.end = tokens[index + 1].span.end;
        if (tokens[index + 2].text == "=" && op.span.end == tokens[index + 2].span.begin) {
            op.text = ">>=";
            op.span.end = tokens[index + 2].span.end;
        }
    }
    return op;
}

void Parser::consume(Token op) {
    do {
        advance();
    } while (end < op.span.end);
}

bool Parser::assignment(std::string_view op) {
    return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" ||
           op == "%=" || op == "&=" || op == "|=" || op == "xor=" ||
           op == "<<=" || op == ">>=";
}

Result<Assignment> Parser::parse_assignment(ParsentRef lhs, Token op, bool allow_struct_init) {
    consume(op);
    auto rhs = expression(1, allow_struct_init);
    if (!rhs)
        return rhs.error();
    auto compound = op.text == "=" ? std::string{} :
        std::string(op.text.substr(0, op.text.size() - 1));
    return Assignment{lhs, *rhs, op.span, std::move(compound)};
}

Result<ParsentRef> Parser::dot(ParsentRef lhs, std::size_t begin, Span op) {
    if (constructor_subject_used) {
        auto name = std::get_if<Name>(&parsent[lhs].as);
        if (name && name->text == "_")
            *constructor_subject_used = true;
    }
    if (token.kind != TokenKind::word && token.kind != TokenKind::digits &&
        token.text != "(" && token.text != "-") {
        auto error = expected("expected name, position or parenthesized operand after '.'");
        if (!analysis_errors || (token.kind != TokenKind::end && token.text != ";" &&
                                 token.text != "}" && token.text != "," && token.text != ")"))
            return error;
        analysis_errors->push_back(error);
        const auto ref = ParsentRef{parsent.nodes.size()};
        const auto empty = Span{op.end, op.end};
        parsent.nodes.push_back({empty, Name{"", empty}});
        return node(begin, Dot{lhs, ref}, {op});
    }
    auto rhs = primary();
    if (!rhs)
        return rhs.error();
    return node(begin, Dot{lhs, *rhs}, {op});
}

ParsentRef Parser::make_pointer(ParsentRef target, std::size_t begin, std::vector<Span> operators) {
    auto inner = target;
    while (const auto* group = std::get_if<Group>(&parsent[inner].as)) {
        if (!group->inner)
            break;
        inner = *group->inner;
    }
    if (const auto* mut = std::get_if<MutableTarget>(&parsent[inner].as)) {
        operators.insert(operators.begin(), parsent[inner].operators.front());
        return node(begin, Pointer{mut->operand, true}, std::move(operators));
    }
    return node(begin, Pointer{target}, std::move(operators));
}

bool Parser::pointer_suffix() const {
    const auto& next = tokens[index + 1];
    auto after = next.text;
    return next.kind == TokenKind::end || after == "[" || after == "*" ||
           after == "]" || after == ")" || after == "}" || after == ";" ||
           after == "," || after == "=" || after == ">" || after == "=>" || after == "<=>" ||
           after == "|" || after == "{" ||
           after == "in" || after == "as" || after == "mut";
}
} // namespace islang::parser
