#include "parser.hpp"
#include "compiler/lexer/lexer.hpp"

namespace islang {
namespace {
using namespace parser;

class Parser {
    const std::vector<Token>& tokens;
    std::size_t               index{};
    Token                     token;
    std::size_t               end{};
    Parsent&                  parsent;
    std::vector<std::optional<std::size_t>> angle_closes;
    std::optional<std::size_t>            angle_end;
    bool*                                constructor_subject_used{};

    // An attached '<' can open a form application at the current delimiter level.
    void pair_angles() {
        std::vector<std::size_t> opens;
        std::vector<std::size_t> floors{0};
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            auto text = tokens[i].text;
            if (text == "(" || text == "[" || text == "{") {
                floors.push_back(opens.size());
            } else if (text == ")" || text == "]" || text == "}") {
                if (floors.size() > 1) {
                    opens.resize(floors.back());
                    floors.pop_back();
                }
            } else if (text == "<" && i != 0 && tokens[i - 1].span.end == tokens[i].span.begin) {
                opens.push_back(i);
            } else if (text == ">" && opens.size() > floors.back()) {
                if (starts_right_shift(i, opens.size() - floors.back())) {
                    ++i;
                    continue;
                }
                angle_closes[opens.back()] = i;
                opens.pop_back();
            }
        }
    }

    bool starts_right_shift(std::size_t i, std::size_t depth) const {
        if (i + 2 >= tokens.size() || tokens[i + 1].text != ">" ||
            tokens[i].span.end != tokens[i + 1].span.begin)
            return false;
        const auto& rhs = tokens[i + 2];
        if (rhs.kind == TokenKind::digits || rhs.kind == TokenKind::real)
            return true;
        if (rhs.kind == TokenKind::word)
            return rhs.text != "in" && rhs.text != "else" && rhs.text != "xor";
        return depth == 1 && rhs.text == "(";
    }

    void advance() {
        end   = token.span.end;
        token = tokens[++index];
    }

    bool take(std::string_view text) {
        if (token.text != text)
            return false;
        advance();
        return true;
    }

    Diag expected(std::string text) const {
        return {DiagId::expected_token, token.span, std::move(text)};
    }

    Name take_name() {
        Name result{std::string(token.text), token.span};
        advance();
        return result;
    }

    Result<Name> kind_name() {
        if (token.kind != TokenKind::word)
            return expected("expected form kind");
        return take_name();
    }

    Result<Name> name() {
        if (token.kind != TokenKind::word || token.text == "let" || token.text == "mut" ||
            token.text == "enum" || token.text == "union" || token.text == "static" ||
            token.text == "use" || token.text == "struct" || token.text == "const" ||
            token.text == "space" || token.text == "pub" || token.text == "type" ||
            token.text == "mod" || token.text == "in" || token.text == "xor" ||
            token.text == "fn" || token.text == "form" || token.text == "if" ||
            token.text == "match" || token.text == "while" || token.text == "loop" || token.text == "return" ||
            token.text == "done" || token.text == "break" || token.text == "continue" ||
            token.text == "else" || token.text == "true" || token.text == "false")
            return Diag{DiagId::expected_name, token.span, "expected identifier"};
        return take_name();
    }

    ParsentRef node(std::size_t begin, AstNodeAs form, std::vector<Span> operators = {},
                    std::optional<std::size_t> body_start = {}) {
        ParsentRef ref{parsent.nodes.size()};
        parsent.nodes.push_back({{begin, end}, std::move(form), std::move(operators), body_start});
        return ref;
    }

    Span previous() const {
        return tokens[index - 1].span;
    }

    Result<ParsentRef> qualify(ParsentRef base) {
        Path form{base, {}};
        std::vector<Span> operators;
        do {
            operators.push_back(previous());
            auto label = name();
            if (!label)
                return label.error();
            form.names.push_back(std::move(label).value());
        } while (take("::"));
        return node(parsent[base].span.begin, std::move(form), std::move(operators));
    }

    Result<TuplePart> tuple_part() {
        std::optional<Name> label;
        if (token.kind == TokenKind::word && tokens[index + 1].text == ":") {
            auto parsed = name();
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

    Result<ParsentRef> path() {
        auto begin = token.span.begin;
        auto label = name();
        if (!label)
            return label.error();
        auto ref = node(begin, std::move(label).value());

        // The atomic operand of @ and @: includes its qualified name.
        if (take("::"))
            return qualify(ref);
        return ref;
    }

    Result<ParsentRef> parse_const(std::size_t begin, bool allow_struct_init = true) {
        const Span keyword{begin, begin + 5};
        if (!take("{")) {
            // Parentheses within the operand group terms; they do not end const.
            auto operand = expression(1, allow_struct_init);
            if (!operand)
                return operand.error();
            return node(begin, ConstExpr{*operand}, {keyword});
        }
        const auto body_start = previous().begin;
        auto body = block(true);
        if (!body)
            return body.error();
        if (!take("}"))
            return expected("expected '}'");
        return node(begin, ConstScope{std::move(body).value()}, {keyword}, body_start);
    }

    Result<ParsentRef> parse_struct(std::size_t begin) {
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

    Result<ParsentRef> parse_match(std::size_t begin, Span keyword) {
        auto subject = expression(1, false);
        if (!subject)
            return subject.error();
        if (!take("{"))
            return expected("expected '{' after match subject");
        auto body_start = previous().begin;
        Match match{*subject, {}};
        std::vector<Span> operators{keyword, previous()};
        while (token.text != "}") {
            std::optional<ParsentRef> variant;
            std::optional<Name> payload;
            if (!take("_")) {
                auto label = path();
                if (!label)
                    return label.error();
                variant = *label;
                if (take("(")) {
                    if (token.text != ")") {
                        auto binding = name();
                        if (!binding)
                            return binding.error();
                        payload = std::move(binding).value();
                    }
                    if (!take(")"))
                        return expected("expected ')' after match binding");
                }
            }
            if (!take("=>"))
                return expected("expected '=>' after match pattern");
            operators.push_back(previous());
            auto value = expression();
            if (!value)
                return value.error();
            match.arms.push_back({variant, std::move(payload), *value});
            if (!take(",") && !take(";"))
                break;
        }
        if (!take("}"))
            return expected("expected '}' after match arms");
        operators.push_back(previous());
        return node(begin, std::move(match), std::move(operators), body_start);
    }

    static bool is_update(std::string_view op) {
        return op == "++" || op == "--";
    }

    static bool is_prefix(std::string_view op) {
        return op == "!" || op == "*" || op == "&" || op == "+" || op == "-" ||
               op == "~" || is_update(op);
    }

    static bool is_postfix(std::string_view op) {
        return op == "!" || op == "*" || is_update(op);
    }

    ParsentRef apply_unary(Token op, ParsentRef operand, std::size_t begin, bool prefix,
                           std::vector<Span> operators) {
        if (is_update(op.text))
            return node(begin, Update{operand, op.text == "++", prefix}, std::move(operators));
        if (op.text == "!")
            return prefix ? node(begin, LogicalNot{operand}, std::move(operators))
                          : node(begin, Solve{operand}, std::move(operators));
        if (op.text == "*" && !prefix)
            return node(begin, Pointer{operand}, std::move(operators));
        if (op.text == "*" || op.text == "&")
            return node(begin, Indirect{operand, op.text == "&"}, std::move(operators));
        return node(begin, Unary{operand, std::string(op.text)}, std::move(operators));
    }

    Result<ParsentRef> dot(ParsentRef lhs, std::size_t begin, Span op) {
        if (constructor_subject_used) {
            auto name = std::get_if<Name>(&parsent[lhs].as);
            if (name && name->text == "_")
                *constructor_subject_used = true;
        }
        if (token.kind != TokenKind::word && token.kind != TokenKind::digits &&
            token.text != "(" && token.text != "-")
            return expected("expected name, position or parenthesized operand after '.'");
        auto rhs = primary();
        if (!rhs)
            return rhs.error();
        return node(begin, Dot{lhs, *rhs}, {op});
    }

    ParsentRef implicit_subject(std::size_t at) {
        auto ref = ParsentRef{parsent.nodes.size()};
        parsent.nodes.push_back({{at, at}, Name{"_", {at, at}}});
        return ref;
    }

    Result<ParsentRef> primary(bool allow_struct_init = true) {
        auto begin = token.span.begin;
        if (take(".")) {
            auto op = previous();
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
                operators.push_back(token.span);
                advance();
            }
            auto operand = postfix(allow_struct_init);
            if (!operand)
                return operand.error();
            return apply_unary(op, *operand, begin, !reversed, std::move(operators));
        }
        if (take("match"))
            return parse_match(begin, previous());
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
            auto body = expression();
            if (!body)
                return body.error();
            return node(begin, While{{}, *body, {}}, {keyword});
        }
        if (take("return"))
            return parse_exit(begin, ExitKind::return_);
        if (take("done"))
            return parse_exit(begin, ExitKind::done);
        if (take("break"))
            return parse_exit(begin, ExitKind::break_);
        if (take("continue"))
            return node(begin, Exit{ExitKind::continue_, {}});
        if (take("enum"))
            return parse_enum(begin);
        if (take("fn"))
            return parse_fn(begin);
        if (take("form"))
            return parse_form(begin);
        if (take("type")) {
            auto keyword = previous();
            auto underlying = postfix(false);
            if (!underlying)
                return underlying.error();
            return node(begin, Type{*underlying}, {keyword});
        }
        if (take("@")) {
            std::vector<Span> operators{previous()};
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
        if (take("let"))
            return region_form(begin);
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
                auto element = expression();
                if (!element)
                    return element.error();
                init.elements.push_back(*element);
                if (!take(","))
                    break;
            }
            if (!take("]"))
                return expected("expected ',' or ']' after array element");
            return node(begin, std::move(init), {open, previous()});
        }
        bool space      = take("space");
        if (!space && take("struct"))
            return parse_struct(begin);
        bool union_type = !space && take("union");
        if (space || union_type || token.text == "{") {
            if (!take("{"))
                return expected("expected '{'");
            const auto body_start = previous().begin;
            auto body = block(true, union_type);
            if (!body)
                return body.error();
            if (!take("}"))
                return expected("expected '}'");
            if (space)
                return node(begin, Space{std::move(body).value()}, {}, body_start);
            if (union_type)
                return node(begin, Union{std::move(body).value()}, {}, body_start);
            return node(begin, std::move(body).value());
        }
        if (token.kind == TokenKind::string) {
            std::string text(token.text);
            advance();
            return node(begin, StringLiteral{std::move(text)});
        }
        bool negative = take("-");
        if (negative || token.kind == TokenKind::digits || token.kind == TokenKind::real) {
            const bool real = token.kind == TokenKind::real;
            if (!real && token.kind != TokenKind::digits)
                return expected("expected numeric literal");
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
        return path();
    }

    Result<ParsentRef> parse_exit(std::size_t begin, ExitKind kind) {
        auto keyword = previous();
        Exit exit{kind, {}};
        if (token.kind != TokenKind::end && token.text != ";" && token.text != "}" &&
            token.text != ")" && token.text != "," && token.text != "else" && index != angle_end)
        {
            auto value = expression();
            if (!value)
                return value.error();
            exit.value = *value;
        }
        return node(begin, exit, {keyword});
    }

    Result<ParsentRef> parse_control(std::size_t begin, bool is_while) {
        std::vector<Span> operators{previous()};
        bool parenthesized = take("(");
        // A brace immediately after an unparenthesized condition starts the arm.
        auto condition = expression(1, parenthesized);
        if (!condition)
            return condition.error();
        if (parenthesized && !take(")"))
            return expected("expected ')' after condition");
        if (!parenthesized && token.text != "{")
            return expected("expected '{' after condition");

        auto body = parenthesized ? expression() : primary();
        if (!body)
            return body.error();

        std::optional<ParsentRef> alternative;
        if (take("else")) {
            operators.push_back(previous());
            if (!parenthesized && token.text != "{" && token.text != "if")
                return expected("expected '{' or if after else");
            auto arm = parenthesized ? expression() : primary();
            if (!arm)
                return arm.error();
            alternative = *arm;
        }
        if (is_while)
            return node(begin, While{*condition, *body, alternative}, std::move(operators));
        return node(begin, Conditional{*condition, *body, alternative}, std::move(operators));
    }

    Result<ParsentRef> parse_enum(std::size_t begin) {
        if (!take("{"))
            return expected("expected '{' after enum");
        const auto body_start = previous().begin;
        Enum form;
        while (token.text != "}") {
            auto label = name();
            if (!label)
                return label.error();
            std::optional<ParsentRef> payload;
            if (token.text == "(") {
                // Reuse the type forms for a single payload, tuple payload, and unit.
                auto type = primary();
                if (!type)
                    return type.error();
                payload = *type;
            }
            form.variants.push_back({std::move(label).value(), payload});
            if (!take(","))
                break;
        }
        if (!take("}"))
            return expected("expected '}' after enum variants");
        return node(begin, std::move(form), {}, body_start);
    }

    Result<ParsentRef> parse_fn(std::size_t begin) {
        std::vector<Span> operators;
        if (!take("("))
            return expected("expected parameter list");
        std::vector<Parameter> parameters;
        if (token.text != ")") {
            do {
                std::optional<Name> label;
                if (token.kind == TokenKind::word && tokens[index + 1].text == ":") {
                    auto identifier = name();
                    if (!identifier)
                        return identifier.error();
                    label = std::move(identifier).value();
                    advance();
                }
                auto type = expression();
                if (!type)
                    return type.error();
                parameters.push_back({std::move(label), *type});
            } while (take(","));
        }
        if (!take(")"))
            return expected("expected ')' after fn parameters");
        ParsentRef result;
        if (take(":")) {
            operators.push_back(previous());
            auto type = postfix(false);
            if (!type)
                return type.error();
            result = *type;
        } else if (token.text == "{") {
            result = node(end, Group{});
        } else {
            return expected("expected fn result type");
        }
        Fn form{std::move(parameters), result, {}};
        std::optional<std::size_t> body_start;
        if (token.text == "{") {
            body_start = token.span.begin;
            auto body = primary();
            if (!body)
                return body.error();
            form.body = *body;
        } else if (take("=>")) {
            body_start = previous().begin;
            operators.push_back(previous());
            auto body = expression();
            if (!body)
                return body.error();
            form.body = *body;
        }
        return node(begin, std::move(form), std::move(operators), body_start);
    }

    Result<std::vector<FormParameter>> form_parameters(bool default_type = false) {
        if (!take("<"))
            return expected("expected '<' after form");
        std::vector<FormParameter> parameters;
        while (token.text != ">") {
            auto label = name();
            if (!label)
                return label.error();
            Name constraint{"type", label->span};
            if (take(":")) {
                auto kind = kind_name();
                if (!kind)
                    return kind.error();
                constraint = std::move(kind).value();
            } else if (!default_type) {
                return expected("expected ':' after form parameter");
            }
            parameters.push_back({std::move(label).value(), std::move(constraint)});
            if (!take(","))
                break;
        }
        if (!take(">"))
            return expected("expected '>' after form parameters");
        return parameters;
    }

    Result<ParsentRef> parse_form(std::size_t begin) {
        auto parameters = form_parameters();
        if (!parameters)
            return parameters.error();
        if (!take(":"))
            return expected("expected ':' before form result kind");
        auto result = kind_name();
        if (!result)
            return result.error();
        if (take("=>")) {
            auto arrow = previous();
            auto body = expression();
            if (!body)
                return body.error();
            return node(begin, Form{std::move(parameters).value(), std::move(result).value(), *body},
                        {arrow}, arrow.begin);
        }
        if (!take("{"))
            return expected("expected '=>' or '{' after form result kind");
        const auto body_start = previous().begin;
        auto body = block(true);
        if (!body)
            return body.error();
        if (!take("}"))
            return expected("expected '}' after form body");
        return node(begin,
                    Form{std::move(parameters).value(), std::move(result).value(),
                         std::move(body).value()}, {}, body_start);
    }

    static int precedence(std::string_view op) {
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

    static bool assignment(std::string_view op) {
        return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" ||
               op == "%=" || op == "&=" || op == "|=" || op == "xor=" ||
               op == "<<=" || op == ">>=";
    }

    Token statement_operator() const {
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

    void consume(Token op) {
        do {
            advance();
        } while (end < op.span.end);
    }

    bool try_form_arguments(std::vector<ParsentRef>& arguments, std::vector<Span>& operators) {
        auto close = angle_closes[index];
        if (!close)
            return false;
        const auto& after = tokens[*close + 1];
        if ((after.kind == TokenKind::word && after.text != "else" && after.text != "in" && after.text != "xor") ||
            after.kind == TokenKind::digits || after.kind == TokenKind::real ||
            after.kind == TokenKind::string)
            return false;

        const auto open       = index;
        const auto prior_end  = end;
        const auto node_count = parsent.nodes.size();
        const auto outer_end  = angle_end;
        angle_end             = close;
        advance();

        const auto argument_count = arguments.size();
        bool valid = true;
        while (index != close) {
            auto argument = expression();
            if (!argument) {
                valid = false;
                break;
            }
            arguments.push_back(*argument);
            if (!take(",") && !take(";"))
                break;
        }
        angle_end = outer_end;
        if (valid && index == close) {
            operators.push_back(tokens[open].span);
            advance();
            operators.push_back(previous());
            return true;
        }

        // An unmatched comparison must leave the ordinary infix parse intact.
        parsent.nodes.resize(node_count);
        arguments.resize(argument_count);
        index = open;
        token = tokens[open];
        end   = prior_end;
        angle_closes[open].reset();
        return false;
    }

    std::optional<ParsentRef> try_form_application(ParsentRef callee, std::size_t begin,
                                                  std::optional<ParsentRef> first = {},
                                                  std::vector<Span> operators = {}) {
        FormApplication application{callee, {}};
        if (first)
            application.arguments.push_back(*first);
        if (!try_form_arguments(application.arguments, operators))
            return {};
        while (token.text == "<" && try_form_arguments(application.arguments, operators)) {}
        return node(begin, std::move(application), std::move(operators));
    }

    Result<ParsentRef> parse_call(ParsentRef callee, std::size_t begin,
                                  std::optional<ParsentRef> first = {},
                                  std::vector<Span> operators = {}) {
        Call call{callee, {}};
        if (first)
            call.arguments.push_back(*first);
        while (take("(")) {
            operators.push_back(previous());
            if (token.text != ")") {
                do {
                    auto arg = expression();
                    if (!arg)
                        return arg.error();
                    call.arguments.push_back(*arg);
                } while (take(",") || take(";"));
            }
            if (!take(")"))
                return expected("expected ')'");
            operators.push_back(previous());
        }
        return node(begin, std::move(call), std::move(operators));
    }

    Result<ParsentRef> parse_call_sugar(ParsentRef first, std::size_t begin) {
        const bool wrapper = token.text == "->";
        const auto op = token.span;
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

    bool pointer_suffix() const {
        const auto& next = tokens[index + 1];
        auto after = next.text;
        return next.kind == TokenKind::end || after == "[" || after == "*" ||
               after == "]" || after == ")" || after == "}" || after == ";" ||
               after == "," || after == "=" || after == ">" || after == "=>" || after == "{" ||
               after == "in";
    }

    Result<ParsentRef> parse_subscript(ParsentRef base, std::size_t begin, Span open) {
        if (take("]"))
            return node(begin, Slice{base, {}, {}, false}, {open, previous()});

        std::optional<ParsentRef> lower;
        if (token.text != "..") {
            auto index = expression();
            if (!index)
                return index.error();
            lower = *index;
        }
        if (take("..")) {
            auto range = previous();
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

        auto result = node(begin, Subscript{base, *lower}, {open});
        while (take(";")) {
            auto separator = previous();
            auto index = expression();
            if (!index)
                return index.error();
            result = node(begin, Subscript{result, *index}, {separator});
        }
        if (token.text == ",")
            return expected("use ';' or successive brackets for multiple array dimensions or indices");
        if (!take("]"))
            return expected("expected ']'");
        auto& suffix = parsent.nodes[static_cast<std::size_t>(result)];
        suffix.span.end = end;
        suffix.operators.push_back(previous());
        return result;
    }

    Result<Assignment> parse_assignment(ParsentRef lhs, Token op) {
        consume(op);
        auto rhs = expression();
        if (!rhs)
            return rhs.error();
        auto compound = op.text == "=" ? std::string{} :
            std::string(op.text.substr(0, op.text.size() - 1));
        return Assignment{lhs, *rhs, op.span, std::move(compound)};
    }

    bool starts_binding() const {
        if (token.text == "use" || token.text == "pub")
            return true;
        if (token.kind == TokenKind::end)
            return false;
        auto word = tokens[index + 1].kind == TokenKind::word;
        if (token.text == "let" && tokens[index + 1].text == "{")
            return true;
        return word && (token.text == "let" || token.text == "fn" || token.text == "form" ||
                        token.text == "struct" ||
                        (token.text == "const" && tokens[index + 2].text == "="));
    }

    Result<ParsentRef> parse_initializer(ParsentRef type, std::size_t begin, Span open) {
        bool uses_subject = false;
        auto enclosing = constructor_subject_used;
        constructor_subject_used = &uses_subject;
        auto result = initializer(type, begin, open, uses_subject);
        constructor_subject_used = enclosing;
        return result;
    }

    Result<ParsentRef> initializer(ParsentRef type, std::size_t begin, Span open,
                                   const bool& uses_subject) {
        StructInit init{type, {}};
        if (token.kind == TokenKind::word && tokens[index + 1].text == "=") {
            auto member = name();
            if (!member)
                return member.error();
            init.member = std::move(member).value();
            advance();
        }
        Scope body;
        bool scoped = false;
        while (token.text != "}") {
            scoped |= !init.member && starts_binding();
            if (!init.member && token.kind == TokenKind::word && tokens[index + 1].text == ":") {
                auto label = name();
                if (!label)
                    return label.error();
                auto colon = token.span;
                advance();
                auto rhs = expression();
                if (!rhs)
                    return rhs.error();
                auto base = implicit_subject(label->span.begin);
                auto name_span = label->span;
                auto field = ParsentRef{parsent.nodes.size()};
                parsent.nodes.push_back({name_span, std::move(label).value()});
                auto lhs = ParsentRef{parsent.nodes.size()};
                parsent.nodes.push_back({name_span, Dot{base, field}});
                body.statements.emplace_back(Assignment{lhs, *rhs, colon, {}, true});
                scoped = true;
            } else if (!init.member && starts_binding()) {
                auto item = statement(body, true, false);
                if (!item)
                    return item.error();
                continue;
            } else {
                auto arg = expression();
                if (!arg)
                    return arg.error();
                auto op = statement_operator();
                if (!init.member && assignment(op.text)) {
                    auto item = parse_assignment(*arg, op);
                    if (!item)
                        return item.error();
                    body.statements.emplace_back(std::move(item).value());
                    scoped = true;
                } else if (!init.member && (scoped || token.text == ";")) {
                    body.statements.emplace_back(DoStmt{*arg});
                    scoped = true;
                } else {
                    init.arguments.push_back(*arg);
                }
            }
            if (!take(",") && !take(";"))
                break;
        }
        if (!take("}"))
            return expected("expected '}' after initializer");
        if (scoped || (uses_subject && !init.member)) {
            body.introduces_done = false;
            init.body = std::move(body);
        }
        return node(begin, std::move(init), {open, previous()}, open.begin);
    }

    Result<ParsentRef> postfix(bool allow_struct_init = true) {
        auto begin = token.span.begin;
        auto lhs   = primary(allow_struct_init);
        if (!lhs)
            return lhs.error();
        for (;;) {
            if (take("::")) {
                auto selected = qualify(*lhs);
                if (!selected)
                    return selected.error();
                lhs = *selected;
            } else if (take(".")) {
                lhs = dot(*lhs, begin, previous());
                if (!lhs)
                    return lhs.error();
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
            } else if (token.text == "^" && is_prefix(tokens[index + 1].text)) {
                auto marker = token.span;
                advance();
                auto op = token;
                advance();
                lhs = apply_unary(op, *lhs, begin, true, {marker, op.span});
            } else if (token.text == "->" || token.text == "^") {
                lhs = parse_call_sugar(*lhs, begin);
                if (!lhs)
                    return lhs.error();
            } else if (allow_struct_init && take("{")) {
                lhs = parse_initializer(*lhs, begin, previous());
                if (!lhs)
                    return lhs.error();
            } else if (token.text == "*" && token.span.begin == end && pointer_suffix()) {
                advance();
                lhs = node(begin, Pointer{*lhs}, {previous()});
            } else if (take("[")) {
                lhs = parse_subscript(*lhs, begin, previous());
                if (!lhs)
                    return lhs.error();
            } else
                break;
        }
        return lhs;
    }

    Result<ParsentRef> expression(int minimum = 1, bool allow_struct_init = true) {
        auto begin = token.span.begin;
        auto lhs   = postfix(allow_struct_init);
        if (!lhs)
            return lhs.error();
        while (index != angle_end) {
            auto op = statement_operator();
            bool greater_equal = op.text == ">" && tokens[index + 1].text == "=" &&
                                 op.span.end == tokens[index + 1].span.begin;
            if (greater_equal) {
                op.text = ">=";
                op.span.end = tokens[index + 1].span.end;
            }
            if (precedence(op.text) < minimum)
                break;
            advance();
            while (end < op.span.end)
                advance();
            auto rhs = expression(precedence(op.text) + 1, allow_struct_init);
            if (!rhs)
                return rhs.error();
            lhs = node(begin, Binary{std::string(op.text), op.span, *lhs, *rhs}, {op.span});
        }
        return lhs;
    }

    Result<ParsentRef> region_form(std::size_t begin) {
        bool mut = take("mut");
        if (token.text != ":")
            return expected("expected ':'");
        return region_after_name(begin, mut);
    }

    Result<ParsentRef> region_after_name(std::size_t begin, bool mut, Scope* enclosing = nullptr) {
        std::vector<Span> operators;
        if (token.text != "=") {
            if (!take(":"))
                return expected("expected ':'");
            operators.push_back(previous());
        }
        Let let{mut, {}, {}};
        if (token.text != "=") {
            if (enclosing && token.text == "struct" && tokens[index + 1].kind == TokenKind::word) {
                auto start = token.span.begin;
                advance();
                auto label = name();
                if (!label)
                    return label.error();
                auto type = parse_struct(start);
                if (!type)
                    return type.error();
                const auto ref = ParsentRef{parsent.nodes.size()};
                parsent.nodes.push_back({label->span, *label});
                enclosing->statements.emplace_back(Declaration{std::move(label).value(), *type});
                let.type = ref;
            } else {
                auto type = postfix(false);
                if (!type)
                    return type.error();
                let.type = *type;
            }
        }
        if (take("=")) {
            operators.push_back(previous());
            auto initial = expression();
            if (!initial)
                return initial.error();
            let.initial = *initial;
        }
        return node(begin, let, std::move(operators));
    }

    Status single_statement_scope(Scope& body, std::size_t first, std::size_t begin,
                                  bool exported) {
        auto keyword = previous();
        if (exported)
            return Diag{DiagId::expected_token, keyword, "scoped binding cannot be exported"};
        if (token.kind == TokenKind::end || token.text == "}")
            return expected("expected a statement after 'in'");

        Scope local;
        local.introduces_done = false;
        for (auto i = first; i < body.statements.size(); ++i)
            local.statements.push_back(std::move(body.statements[i]));
        body.statements.resize(first);
        auto statement_result = statement(local, true, false);
        if (!statement_result)
            return statement_result.error();
        if (local.tail) {
            local.statements.emplace_back(DoStmt{*local.tail});
            local.tail.reset();
        }
        body.statements.emplace_back(DoStmt{node(begin, std::move(local), {keyword})});
        return std::monostate{};
    }

    Status declaration_list(Scope& body, bool regions, bool implicit_fields, bool exported = false,
                            bool is_static = false, std::optional<std::size_t> binding_begin = {}) {
        auto first = body.statements.size();
        bool grouped = !implicit_fields && take("{");
        do {
            auto begin = token.span.begin;
            bool mut   = regions && take("mut");
            auto label = name();
            if (!label)
                return label.error();
            if (!regions && !take("="))
                return expected("expected '='");
            auto binding_operator = regions ? std::nullopt : std::optional{previous()};
            auto value = regions ? region_after_name(begin, mut, &body) : expression();
            if (!value)
                return value.error();
            body.statements.emplace_back(
                Declaration{std::move(label).value(), *value, exported, is_static, binding_operator});
            if (implicit_fields && take(","))
                return std::monostate{};
            if (!take(","))
                break;
            if ((grouped || implicit_fields) && token.text == "}")
                break;
        } while (true);
        if (grouped) {
            if (!take("}"))
                return expected("expected '}'");
        }
        if (!implicit_fields && take("in"))
            return single_statement_scope(body, first, binding_begin.value_or(previous().begin), exported);
        if (grouped)
            take(";");
        else if (!(implicit_fields && token.text == "}") && !take(";"))
            return expected("expected ';'");
        return std::monostate{};
    }

    Result<bool> statement(Scope& body, bool braced, bool members) {
        const auto first = body.statements.size();
        const auto start = token.span.begin;
        bool exported = take("pub");
        if (token.text == "mod") {
            const auto begin = token.span.begin;
            if (braced)
                return expected("mod is only allowed at the top level of a file");
            advance();
            auto label = name();
            if (!label)
                return label.error();
            std::optional<std::string> path;
            if (take("=")) {
                if (token.kind != TokenKind::string)
                    return expected("expected source path");
                path = std::string(token.text.substr(1, token.text.size() - 2));
                advance();
            }
            auto module = node(begin, Mod{*label, std::move(path)});
            body.statements.emplace_back(Declaration{std::move(label).value(), module, exported});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported);
                if (!status)
                    return status.error();
            } else if (!take(";")) {
                return expected("expected ';' after mod declaration");
            }
            return true;
        }
        if (token.text == "fn" && tokens[index + 1].kind == TokenKind::word) {
            const auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            auto fn = parse_fn(begin);
            if (!fn)
                return fn.error();
            auto fn_body = std::get<Fn>(parsent[*fn].as).body;
            if (!fn_body)
                return expected("expected body for named fn");
            const bool block_body = std::holds_alternative<Scope>(parsent[*fn_body].as);
            body.statements.emplace_back(Declaration{std::move(label).value(), *fn, exported});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported);
                if (!status)
                    return status.error();
            } else if (!take(";") && !block_body && token.kind != TokenKind::end && token.text != "}") {
                return expected("expected ';' after fn definition");
            }
            return true;
        }
        if (token.text == "const" && tokens[index + 1].kind == TokenKind::word &&
            tokens[index + 2].text == "=")
        {
            const auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            advance();
            const auto equal = previous();
            auto target = parse_const(begin);
            if (!target)
                return target.error();
            body.statements.emplace_back(
                Declaration{std::move(label).value(), *target, exported, false, equal});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported);
                if (!status)
                    return status.error();
            } else if (!take(";")) {
                return expected("expected ';' after const binding");
            }
            return true;
        }
        if (exported && token.text != "use")
            return expected("expected use, mod, const binding or named fn after pub");
        if (take("use")) {
            if (token.text != "{" &&
                !(token.kind == TokenKind::word && tokens[index + 1].text == "="))
            {
                if (exported)
                    return expected("expected named export");
                auto space = expression();
                if (!space)
                    return space.error();
                body.statements.emplace_back(Import{*space});
                if (take("in")) {
                    auto status = single_statement_scope(body, first, start, false);
                    if (!status)
                        return status.error();
                } else if (!take(";")) {
                    return expected("expected ';'");
                }
                return true;
            }
            if (auto status = declaration_list(body, false, false, exported, false, start); !status)
                return status.error();
            return true;
        }
        if (token.text == "form" && tokens[index + 1].kind == TokenKind::word) {
            auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            auto form = parse_form(begin);
            if (!form)
                return form.error();
            body.statements.emplace_back(Declaration{std::move(label).value(), *form});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, false);
                if (!status)
                    return status.error();
                return true;
            }
            if (!std::holds_alternative<Scope>(std::get<Form>(parsent[*form].as).body) &&
                token.kind != TokenKind::end && token.text != "}" && token.text != ";")
                return expected("expected ';' after form definition");
            take(";");
            return true;
        }
        if (token.text == "struct" && tokens[index + 1].kind == TokenKind::word) {
            auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            std::optional<std::vector<FormParameter>> parameters;
            if (token.text == "<") {
                auto parsed = form_parameters(true);
                if (!parsed)
                    return parsed.error();
                parameters = std::move(parsed).value();
            }
                auto structure = parse_struct(begin);
                if (!structure)
                    return structure.error();
                auto type = *structure;
            if (parameters)
                type = node(begin, Form{std::move(*parameters), Name{"type", label->span}, type});
            body.statements.emplace_back(Declaration{std::move(label).value(), type});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, false);
                if (!status)
                    return status.error();
            } else {
                take(";");
            }
            return true;
        }
        if (token.text == "let") {
            auto next = tokens[index + 1];
            if (next.text == "mut")
                next = tokens[index + 2];
            if (next.kind == TokenKind::word || next.text == "{") {
                advance();
                if (auto status = declaration_list(body, true, false, false, false, start); !status)
                    return status.error();
                return true;
            }
        }
        if (members && take("static")) {
            if (auto status = declaration_list(body, true, true, false, true); !status)
                return status.error();
            return true;
        }
        if (members && token.kind == TokenKind::word &&
            (tokens[index + 1].text == ":" || tokens[index + 1].text == "=") &&
            token.text != "let")
        {
            if (auto status = declaration_list(body, true, true); !status)
                return status.error();
            return true;
        }
        {
            auto lhs = expression();
            if (!lhs)
                return lhs.error();
            auto op = statement_operator();
            if (assignment(op.text)) {
                auto item = parse_assignment(*lhs, op);
                if (!item)
                    return item.error();
                body.statements.emplace_back(std::move(item).value());
            } else if (token.text == ";") {
                if (std::holds_alternative<Let>(parsent[*lhs].as))
                    body.statements.emplace_back(Declaration{std::nullopt, *lhs});
                else
                    body.statements.emplace_back(DoStmt{*lhs});
            } else {
                if (token.kind != TokenKind::end && !(braced && token.text == "}"))
                    return expected("unexpected token after result");
                body.tail = *lhs;
                return false;
            }
        }
        if (!take(";"))
            return expected("expected ';'");
        return true;
    }

    void recover_statement(std::size_t start) {
        // Scan from the start of the failed statement so delimiters consumed
        // before the error still count towards its nesting depth.
        std::size_t braces = 0;
        for (auto i = start; i + 1 < tokens.size(); ++i) {
            const auto spelling = tokens[i].text;
            if (i > start && i >= index && braces == 0 &&
                (spelling == "use" || spelling == "pub" || spelling == "mod" ||
                 spelling == "let" || spelling == "fn" || spelling == "form" ||
                 spelling == "struct" || spelling == "const"))
            {
                while (index < i)
                    advance();
                return;
            }
            if (spelling == "{")
                ++braces;
            if (spelling == "}" && braces)
                --braces;
            if (spelling == ";" && braces == 0 && i >= index) {
                while (index <= i)
                    advance();
                return;
            }
        }
        while (token.kind != TokenKind::end)
            advance();
    }

    Result<Scope> block(bool braced, bool members = false,
                        std::vector<Diag>* diagnostics = nullptr) {
        Scope body;
        while (token.kind != TokenKind::end && !(braced && token.text == "}")) {
            const auto start = index;
            const auto nodes = parsent.nodes.size();
            const auto statements = body.statements.size();
            auto result = statement(body, braced, members);
            if (result) {
                if (!*result)
                    break;
                continue;
            }
            if (!diagnostics)
                return result.error();
            if (token.kind != TokenKind::invalid || result.error().span.begin != token.span.begin)
                diagnostics->push_back(result.error());
            parsent.nodes.resize(nodes);
            body.statements.resize(statements);
            angle_end.reset();
            recover_statement(start);
        }
        return body;
    }

public:
    Parser(const std::vector<Token>& input, Parsent& storage)
        : tokens(input), token(input.front()), parsent(storage), angle_closes(input.size()) {
        pair_angles();
    }

    Result<Scope> run(std::vector<Diag>* diagnostics) {
        return block(false, false, diagnostics);
    }
};
} // namespace

Result<parser::Parsent> parse(std::string_view source) {
    parser::Parsent parsent;
    auto root = parse_into(source, 0, parsent);
    if (!root)
        return root.error();
    parsent.root = std::move(root).value();
    return parsent;
}

Result<parser::Scope> parse_into(std::string_view source, std::size_t origin,
                                 parser::Parsent& parsent, std::vector<Diag>* diagnostics) {
    const auto first_diagnostic = diagnostics ? diagnostics->size() : 0;
    auto tokens = lex(source, diagnostics);
    if (!tokens) {
        auto diagnostic = tokens.error();
        diagnostic.span.begin += origin;
        diagnostic.span.end += origin;
        return diagnostic;
    }
    auto input = std::move(tokens).value();
    if (diagnostics) {
        for (auto i = first_diagnostic; i < diagnostics->size(); ++i) {
            (*diagnostics)[i].span.begin += origin;
            (*diagnostics)[i].span.end += origin;
        }
    }
    for (auto& token : input) {
        token.span.begin += origin;
        token.span.end += origin;
    }
    return Parser(input, parsent).run(diagnostics);
}
} // namespace islang
