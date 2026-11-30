#include "parser.hpp"
#include "operators.hpp"
#include "compiler/lexer/lexer.hpp"
#include <algorithm>
#include <iterator>
#include <utility>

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
    std::vector<Statement>*              expression_bindings{};
    std::vector<Diag>*                    analysis_errors{};
    FileControls                          controls;
    std::optional<ParsentRef>             root_label;
    std::vector<Diag>                      sugar_errors;

    void use_sugar(Sugar sugar, Span span) {
        if (controls.restricted && !controls.sugars.contains(sugar))
            sugar_errors.push_back({DiagId::invalid_operation, span,
                std::string(sugar_name(sugar)) + " requires #sugar in isprim"});
    }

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
            return rhs.text != "in" && rhs.text != "as" && rhs.text != "else" && rhs.text != "xor";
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

    static bool is_name(const Token& token) {
        constexpr std::string_view reserved[]{
            "let", "mut", "enum", "union", "static", "use", "struct", "const", "space",
            "pub", "type", "as", "mod", "in", "xor", "fn", "form", "if", "match", "while", "loop",
            "return", "done", "break", "continue", "else", "true", "false",
        };
        return token.kind == TokenKind::word &&
               std::ranges::find(reserved, token.text) == std::end(reserved);
    }

    Result<Name> name() {
        if (!is_name(token))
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

    Result<ParsentRef> select_space(ParsentRef base, Span op) {
        SpaceSelection selection{base, {}};
        if (take("*")) {
            use_sugar(Sugar::wildcard_selection, previous());
            selection.items.push_back({{}, {}, previous()});
        } else {
            advance(); // Opening brace.
            while (token.text != "}") {
                auto span = token.span;
                if (take("*")) {
                    selection.items.push_back({{}, {}, span});
                } else {
                    auto item = name();
                    if (!item)
                        return item.error();
                    std::optional<Name> alias;
                    if (take("as")) {
                        auto label = name();
                        if (!label)
                            return label.error();
                        alias = std::move(*label);
                    }
                    selection.items.push_back({std::move(*item), std::move(alias), span});
                }
                if (!take(","))
                    break;
            }
            if (!take("}"))
                return expected("expected '}' after space selection");
        }
        return node(parsent[base].span.begin, std::move(selection), {op});
    }

    Result<ParsentRef> qualify(ParsentRef base) {
        const auto begin = parsent[base].span.begin;
        Path form{base, {}};
        std::vector<Span> operators;
        do {
            auto op = previous();
            if (token.text == "{" || token.text == "*") {
                if (!form.names.empty())
                    base = node(begin, std::move(form), std::move(operators));
                return select_space(base, op);
            }
            operators.push_back(op);
            auto label = name();
            if (!label)
                return label.error();
            form.names.push_back(std::move(*label));
        } while (take("::"));
        return node(begin, std::move(form), std::move(operators));
    }

    Result<ParsentRef> parse_mod(std::size_t begin) {
        Mod module;
        if (token.kind == TokenKind::string) {
            module.string_path = std::string(token.text.substr(1, token.text.size() - 2));
            module.string_span = token.span;
            advance();
        } else {
            do {
                auto segment = name();
                if (!segment)
                    return segment.error();
                module.path.push_back(std::move(*segment));
                if (token.text != "::" || tokens[index + 1].kind != TokenKind::word)
                    break;
                advance();
            } while (true);
        }
        return node(begin, std::move(module));
    }

    std::optional<Name> referenced_name(ParsentRef ref) const {
        const auto& entity = parsent[ref].as;
        if (auto name = std::get_if<Name>(&entity))
            return *name;
        if (auto path = std::get_if<Path>(&entity))
            return path->names.back();
        if (auto module = std::get_if<Mod>(&entity); module && !module->path.empty())
            return module->path.back();
        return {};
    }

    Result<TuplePart> tuple_part() {
        std::optional<Name> label;
        if (is_name(token) && tokens[index + 1].text == ":") {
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

    Result<ParsentRef> path(bool builtin = false) {
        auto begin = builtin ? previous().begin : token.span.begin;
        auto label = name();
        if (!label)
            return label.error();
        auto spelling = std::move(label).value();
        spelling.builtin = builtin;
        auto ref = node(begin, std::move(spelling));

        // The atomic operand of @ and @: includes its qualified name.
        if (take("::"))
            return qualify(ref);
        return ref;
    }

    Result<ParsentRef> control_label() {
        const auto begin = token.span.begin;
        if (!take("@"))
            return expected("expected a name entity for the control label");
        const auto marker = previous();
        auto spelling = name();
        if (!spelling)
            return spelling.error();
        const auto operand_start = spelling->span.begin;
        auto operand = node(operand_start, std::move(spelling).value());
        return node(begin, Retain{operand, false}, {marker});
    }

    bool labeled_block() const {
        return token.text == "@" && is_name(tokens[index + 1]) &&
               tokens[index + 2].text == "{";
    }

    Result<ParsentRef> scope_block(std::size_t begin, std::optional<ParsentRef> label = {}) {
        if (!take("{"))
            return expected("expected '{'");
        const auto body_start = previous().begin;
        auto body = block(true);
        if (!body)
            return body.error();
        if (!take("}"))
            return expected("expected '}'");
        auto result = std::move(body).value();
        result.label = label;
        return node(begin, std::move(result), {}, body_start);
    }

    Result<ParsentRef> postposed_operand(Scope& parsed) {
        if (parsed.tail)
            return *parsed.tail;
        if (parsed.statements.empty())
            return expected("expected 'as' or 'in' in binding expression");
        auto decl = std::get_if<Declaration>(&parsed.statements.back());
        if (!decl || !decl->label)
            return expected("expected a named entity in binding expression");
        if (!expression_bindings)
            return expected("binding expression requires a containing statement");
        const auto spelling = *decl->label;
        for (auto& entry : parsed.statements)
            expression_bindings->push_back(std::move(entry));
        auto ref = ParsentRef{parsent.nodes.size()};
        parsent.nodes.push_back({spelling.span, spelling});
        return ref;
    }

    Result<ParsentRef> function_operand() {
        Scope scope;
        auto enclosing = std::exchange(expression_bindings, &scope.statements);
        auto value = expression();
        expression_bindings = enclosing;
        if (!value || scope.statements.empty())
            return value;
        auto begin = parsent[*value].span.begin;
        scope.tail = *value;
        return node(begin, std::move(scope));
    }

    Result<ParsentRef> parse_const(std::size_t begin, bool allow_struct_init = true) {
        const Span keyword{begin, begin + 5};
        std::optional<ParsentRef> label;
        if (labeled_block()) {
            auto marker = control_label();
            if (!marker)
                return marker.error();
            label = *marker;
        }
        if (!take("{")) {
            // Parentheses within the operand group terms; they do not end const.
            auto enclosing = std::exchange(expression_bindings, nullptr);
            auto operand = expression(1, allow_struct_init);
            expression_bindings = enclosing;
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
        auto result = std::move(body).value();
        result.label = label;
        return node(begin, ConstScope{std::move(result)}, {keyword}, body_start);
    }

    Result<ParsentRef> parse_container(std::size_t begin, bool space) {
        if (!take("{"))
            return expected("expected '{'");
        const auto body_start = previous().begin;
        auto body = block(true, !space);
        if (!body)
            return body.error();
        if (!take("}"))
            return expected("expected '}'");
        if (space)
            return node(begin, Space{std::move(body).value()}, {}, body_start);
        return node(begin, Union{std::move(body).value()}, {}, body_start);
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
        std::optional<ParsentRef> marker;
        if (token.text == "@" && is_name(tokens[index + 1])) {
            use_sugar(Sugar::control_label_prefix, token.span);
            auto label = control_label();
            if (!label)
                return label.error();
            marker = *label;
        }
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
        auto result = node(begin, std::move(match), std::move(operators), body_start);
        if (!marker)
            return result;
        Scope marked;
        marked.label = marker;
        marked.tail = result;
        return node(begin, std::move(marked));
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

    ParsentRef implicit_subject(std::size_t at) {
        auto ref = ParsentRef{parsent.nodes.size()};
        parsent.nodes.push_back({{at, at}, Name{"_", {at, at}}});
        return ref;
    }

    Result<ParsentRef> primary(bool allow_struct_init = true) {
        auto begin = token.span.begin;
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
            std::optional<ParsentRef> label;
            if (token.text == "@") {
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
            return node(begin, While{{}, *body, {}, false, label}, {keyword});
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
        if (labeled_block()) {
            auto marker = control_label();
            if (!marker)
                return marker.error();
            return scope_block(begin, *marker);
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
        if (take("space"))
            return parse_container(begin, true);
        if (take("struct"))
            return parse_struct(begin);
        if (take("union"))
            return parse_container(begin, false);
        if (token.text == "{")
            return scope_block(begin);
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
        const bool builtin = take("::");
        return path(builtin);
    }

    Result<ParsentRef> parse_exit(std::size_t begin, ExitKind kind) {
        auto keyword = previous();
        Exit exit{kind, {}};
        if (kind != ExitKind::return_ && take(":")) {
            auto marker = control_label();
            if (!marker)
                return marker.error();
            exit.label = *marker;
        }
        if (kind == ExitKind::continue_)
            return node(begin, exit, {keyword});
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
        std::optional<ParsentRef> label;
        if (token.text == "@" && is_name(tokens[index + 1])) {
            if (!is_while)
                use_sugar(Sugar::control_label_prefix, token.span);
            auto marker = control_label();
            if (!marker)
                return marker.error();
            label = *marker;
        }
        bool parenthesized = take("(");
        // A brace immediately after an unparenthesized condition starts the arm.
        auto condition = expression(1, parenthesized);
        if (!condition)
            return condition.error();
        if (parenthesized && !take(")"))
            return expected("expected ')' after condition");
        if (!parenthesized && token.text != "{" && !labeled_block())
            return expected("expected '{' after condition");

        auto body = parenthesized ? expression() : primary();
        if (!body)
            return body.error();

        std::optional<ParsentRef> alternative;
        if (take("else")) {
            operators.push_back(previous());
            if (!parenthesized && token.text != "{" && token.text != "if" && !labeled_block())
                return expected("expected '{' or if after else");
            auto arm = parenthesized ? expression() : primary();
            if (!arm)
                return arm.error();
            alternative = *arm;
        }
        if (is_while)
            return node(begin, While{*condition, *body, alternative, !parenthesized, label},
                        std::move(operators));
        auto result = node(begin, Conditional{*condition, *body, alternative, !parenthesized},
                           std::move(operators));
        if (!label)
            return result;
        Scope labeled;
        labeled.label = label;
        labeled.tail = result;
        return node(begin, std::move(labeled));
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

    Result<ParsentRef> parse_fn(std::size_t begin, bool* block_body = nullptr) {
        std::vector<Span> operators;
        if (!take("("))
            return expected("expected parameter list");
        std::vector<std::vector<Parameter>> groups(1);
        if (token.text != ")") {
            for (;;) {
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
                groups.back().push_back({std::move(label), *type});
                if (take(";")) {
                    use_sugar(Sugar::parameter_groups, previous());
                    groups.emplace_back();
                } else if (!take(",")) {
                    break;
                }
            }
        }
        if (!take(")"))
            return expected("expected ')' after fn parameters");
        std::optional<ParsentRef> result;
        if (take(":")) {
            operators.push_back(previous());
            auto type = postfix(false);
            if (!type)
                return type.error();
            result = *type;
        } else if (token.text != "{" && token.text != "=>") {
            return expected("expected fn result type or body");
        }

        std::optional<ParsentRef> body;
        std::optional<std::size_t> body_start;
        if (token.text == "{" || token.text == "=>") {
            const bool block = token.text == "{";
            if (block)
                use_sugar(Sugar::fn_block_body, token.span);
            if (block_body)
                *block_body = block;
            body_start = token.span.begin;
            if (!block) {
                advance();
                operators.push_back(previous());
            }
            auto value = block ? primary() : function_operand();
            if (!value)
                return value.error();
            body = *value;
        }

        // A written result belongs to the last group. For a definition, also
        // construct the intervening result types so explicit recursion can use them.
        const bool prototype = !body && std::ranges::any_of(groups, [](const auto& group) {
            return std::ranges::any_of(group, [](const auto& parameter) { return parameter.name.has_value(); });
        });
        auto type = result;
        auto next = body;
        for (auto i = groups.size(); i-- > 1;) {
            auto& parameters = groups[i];
            auto start = parameters.front().name ? parameters.front().name->span.begin
                                                : parsent[parameters.front().type].span.begin;
            if (body) {
                next = node(start, Fn{parameters, result, next}, {}, body_start);
                if (type) {
                    for (auto& parameter : parameters)
                        parameter.name.reset();
                    auto signature = node(start, Fn{std::move(parameters), type, {}});
                    type = node(start, Group{signature});
                }
                result = type;
            } else {
                // A named prototype can still omit individual parameter names.
                if (prototype)
                    for (auto& parameter : parameters)
                        if (!parameter.name) {
                            auto position = parsent[parameter.type].span.begin;
                            parameter.name = Name{"_", {position, position}};
                        }
                auto signature = node(start, Fn{std::move(parameters), result, {}});
                result = node(start, Group{signature});
            }
        }
        return node(begin, Fn{std::move(groups.front()), result, next},
                    std::move(operators), body_start);
    }

    bool fn_has_names(const Fn& signature) const {
        if (std::ranges::any_of(signature.parameters, [](const auto& parameter) {
                return parameter.name.has_value();
            }))
            return true;
        for (auto ref = signature.result; ref;) {
            if (const auto* next = std::get_if<Fn>(&parsent[*ref].as))
                return fn_has_names(*next);
            const auto* group = std::get_if<Group>(&parsent[*ref].as);
            if (!group)
                break;
            ref = group->inner;
        }
        return false;
    }

    using FormGroups = std::vector<std::vector<FormParameter>>;

    Result<FormGroups> form_parameters(bool default_type = false) {
        if (!take("<"))
            return expected("expected '<' after form");
        FormGroups groups(1);
        while (token.text != ">") {
            auto label = name();
            if (!label)
                return label.error();
            std::optional<ParsentRef> constraint;
            if (take(":")) {
                auto term = postfix(false);
                if (!term)
                    return term.error();
                constraint = *term;
            } else if (default_type) {
                use_sugar(Sugar::form_type_omission, label->span);
                constraint = kind_term("type", label->span.end);
            } else {
                return expected("expected ':' after form parameter");
            }
            groups.back().push_back({std::move(label).value(), *constraint});
            if (take(";")) {
                use_sugar(Sugar::parameter_groups, previous());
                if (token.text == ">")
                    return expected("expected form parameter group after ';'");
                groups.emplace_back();
            } else if (!take(",")) {
                break;
            }
        }
        if (!take(">"))
            return expected("expected '>' after form parameters");
        return groups;
    }

    ParsentRef nest_form(std::size_t begin, FormGroups groups, std::optional<ParsentRef> result,
                         std::variant<ParsentRef, Scope> body, std::vector<Span> operators = {},
                         std::optional<std::size_t> body_start = {}) {
        for (auto i = groups.size(); i-- > 1;) {
            auto start = groups[i].front().name.span.begin;
            body = node(start, Form{std::move(groups[i]), result, std::move(body)}, {}, body_start);
            result = kind_term("form", start);
        }
        return node(begin, Form{std::move(groups.front()), result, std::move(body)},
                    std::move(operators), body_start);
    }

    Result<ParsentRef> parse_form(std::size_t begin, bool* block_body = nullptr) {
        auto parameters = form_parameters();
        if (!parameters)
            return parameters.error();
        std::optional<ParsentRef> result;
        if (take(":")) {
            auto term = postfix(false);
            if (!term)
                return term.error();
            result = *term;
        }
        if (take("=>")) {
            auto arrow = previous();
            auto enclosing = std::exchange(expression_bindings, nullptr);
            auto body = expression();
            expression_bindings = enclosing;
            if (!body)
                return body.error();
            return nest_form(begin, std::move(parameters).value(), result, *body, {arrow}, arrow.begin);
        }
        std::optional<ParsentRef> label;
        if (labeled_block()) {
            auto marker = control_label();
            if (!marker)
                return marker.error();
            label = *marker;
        }
        if (!take("{"))
            return expected("expected '=>' or '{' for form body");
        if (block_body)
            *block_body = true;
        const auto body_start = previous().begin;
        auto body = block(true);
        if (!body)
            return body.error();
        if (!take("}"))
            return expected("expected '}' after form body");
        auto scope = std::move(body).value();
        scope.label = label;
        return nest_form(begin, std::move(parameters).value(), result, std::move(scope), {}, body_start);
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

    std::optional<ParsentRef> try_form_application(ParsentRef callee, std::size_t begin,
                                                  std::optional<ParsentRef> first = {},
                                                  std::vector<Span> operators = {}) {
        auto close = angle_closes[index];
        if (!close)
            return {};
        const auto& after = tokens[*close + 1];
        if ((after.kind == TokenKind::word && after.text != "else" && after.text != "in" &&
             after.text != "as" && after.text != "xor") ||
            after.kind == TokenKind::digits || after.kind == TokenKind::real ||
            after.kind == TokenKind::string)
            return {};

        const auto open       = index;
        const auto prior_end  = end;
        const auto node_count = parsent.nodes.size();
        const auto sugar_count = sugar_errors.size();
        const auto outer_end  = angle_end;
        angle_end             = close;
        std::vector<ParsentRef> arguments;
        if (first)
            arguments.push_back(*first);
        advance();
        operators.push_back(previous());

        bool valid = true;
        while (index != close) {
            auto argument = expression();
            if (!argument) {
                valid = false;
                break;
            }
            arguments.push_back(*argument);
            if (take(";")) {
                if (index == close) {
                    valid = false;
                    break;
                }
                const auto boundary = previous();
                use_sugar(Sugar::argument_groups, boundary);
                operators.push_back(boundary);
                callee = node(begin, FormApplication{callee, std::move(arguments)},
                              std::move(operators));
                arguments.clear();
                operators = {boundary};
            } else if (!take(",")) {
                break;
            }
        }
        angle_end = outer_end;
        if (valid && index == close) {
            advance();
            operators.push_back(previous());
            return node(begin, FormApplication{callee, std::move(arguments)}, std::move(operators));
        }

        // An unmatched comparison must leave the ordinary infix parse intact.
        parsent.nodes.resize(node_count);
        sugar_errors.resize(sugar_count);
        index = open;
        token = tokens[open];
        end   = prior_end;
        angle_closes[open].reset();
        return {};
    }

    Result<ParsentRef> parse_call(ParsentRef callee, std::size_t begin,
                                  std::optional<ParsentRef> first = {},
                                  std::vector<Span> operators = {}) {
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

    Result<ParsentRef> parse_call_sugar(ParsentRef first, std::size_t begin) {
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

    bool pointer_suffix() const {
        const auto& next = tokens[index + 1];
        auto after = next.text;
        return next.kind == TokenKind::end || after == "[" || after == "*" ||
               after == "]" || after == ")" || after == "}" || after == ";" ||
               after == "," || after == "=" || after == ">" || after == "=>" || after == "{" ||
               after == "in" || after == "as";
    }

    Result<ParsentRef> parse_subscript(ParsentRef base, std::size_t begin, Span open,
                                        std::optional<Span> reversal = {}) {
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
        if (token.text == "let") {
            const auto start = index + (tokens[index + 1].text == "mut" ? 2 : 1);
            return tokens[start].text != ":" && tokens[start].text != "=";
        }
        return word && (token.text == "fn" || token.text == "form" ||
                        token.text == "struct" || token.text == "enum" || token.text == "union" ||
                        token.text == "space" || (token.text == "type" && tokens[index + 2].text == "=") ||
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
        Scope body;
        bool scoped = false;
        while (token.text != "}") {
            scoped |= starts_binding();
            if (is_name(token) && tokens[index + 1].text == ":") {
                auto label = name();
                if (!label)
                    return label.error();
                auto colon = token.span;
                use_sugar(Sugar::field_initializer, colon);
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
            } else if (starts_binding()) {
                auto item = statement(body, true, false);
                if (!item)
                    return item.error();
                continue;
            } else {
                auto arg = expression(1, true, false);
                if (!arg)
                    return arg.error();
                auto op = statement_operator();
                if (assignment(op.text)) {
                    auto item = parse_assignment(*arg, op);
                    if (!item)
                        return item.error();
                    body.statements.emplace_back(std::move(item).value());
                    scoped = true;
                } else if ((scoped || token.text == ";")) {
                    if (token.text == "}")
                        init.fn_tail = *arg;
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
        if (scoped || uses_subject) {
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

    Result<ParsentRef> expression(int minimum = 1, bool allow_struct_init = true,
                                  bool allow_assignment = true) {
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
        if (minimum == 1 && index != angle_end && allow_assignment && token.text == "=") {
            auto assign = parse_assignment(*lhs, token);
            if (!assign)
                return assign.error();
            auto span = assign->location;
            return node(begin, std::move(assign).value(), {span});
        }
        if (minimum == 1 && index != angle_end && take("=>")) {
            const auto arrow = previous();
            auto body = function_operand();
            if (!body)
                return body.error();
            return node(begin, FnFromProto{*lhs, *body}, {arrow}, arrow.begin);
        }
        return lhs;
    }

    Result<ParsentRef> region_form(std::size_t begin) {
        bool mut = take("mut");
        return region_after_name(begin, mut);
    }

    Result<ParsentRef> region_after_name(std::size_t begin, bool mut, Scope* enclosing = nullptr) {
        std::vector<Span> operators;
        if (token.text == "=") {
            if (!enclosing)
                use_sugar(Sugar::bare_let, token.span);
        } else {
            if (!take(":"))
                return expected("expected ':'");
            operators.push_back(previous());
        }
        Let let{mut, {}, {}};
        if (token.text == "_" && tokens[index + 1].text == "=")
            advance();
        if (token.text != "=") {
            if (enclosing && token.text == "struct" && tokens[index + 1].kind == TokenKind::word) {
                auto start = token.span.begin;
                use_sugar(Sugar::inline_type_binding, token.span);
                advance();
                auto label = name();
                if (!label)
                    return label.error();
                auto type = parse_struct(start);
                if (!type)
                    return type.error();
                const auto ref = ParsentRef{parsent.nodes.size()};
                parsent.nodes.push_back({label->span, *label});
                const auto constraint = binding_kind("struct", start);
                enclosing->statements.emplace_back(
                    Declaration{std::move(*label), *type, false, false, {}, constraint});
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
                                  bool exported, bool operand) {
        auto keyword = previous();
        use_sugar(Sugar::scoped_binding, keyword);
        if (exported)
            return Diag{DiagId::expected_token, keyword, "scoped binding cannot be exported"};
        if (token.kind == TokenKind::end || token.text == "}")
            return expected("expected a statement after 'in'");

        Scope local;
        local.introduces_done = false;
        local.in_bindings = body.statements.size() - first;
        for (auto i = first; i < body.statements.size(); ++i)
            local.statements.push_back(std::move(body.statements[i]));
        body.statements.resize(first);
        auto statement_result = statement(local, true, false, true);
        if (!statement_result)
            return statement_result.error();
        auto phase = local.tail;
        if (!phase && local.statements.size() == *local.in_bindings + 1)
            if (auto declaration = std::get_if<Declaration>(&local.statements.back()))
                phase = declaration->target;
        if (phase) {
            auto ref = *phase;
            while (auto group = std::get_if<Group>(&parsent[ref].as)) {
                if (!group->inner)
                    break;
                ref = *group->inner;
            }
            const auto& value = parsent[ref].as;
            auto nested = std::get_if<Scope>(&value);
            local.compiletime_bindings = std::holds_alternative<ConstExpr>(value) ||
                                         std::holds_alternative<ConstScope>(value) ||
                                         (nested && nested->compiletime_bindings);
        }
        auto value = node(begin, std::move(local), {keyword});
        if (!operand && take(";"))
            body.statements.emplace_back(DoStmt{value});
        else {
            if (!operand && token.kind != TokenKind::end && token.text != "}")
                return expected("expected ';' after scoped binding");
            body.tail = value;
        }
        return std::monostate{};
    }

    ParsentRef kind_term(std::string spelling, std::size_t position) {
        const auto ref = ParsentRef{parsent.nodes.size()};
        const auto span = Span{position, position};
        parsent.nodes.push_back({span, Name{std::move(spelling), span}});
        return ref;
    }

    BindingConstraint binding_kind(std::string spelling, std::size_t position) {
        return {kind_term(std::move(spelling), position)};
    }

    Result<BindingConstraint> binding_constraint() {
        if (token.text == "=" || (token.text == "_" && tokens[index + 1].text == "=")) {
            if (!take("_"))
                use_sugar(Sugar::use_constraint_omission, token.span);
            return BindingConstraint{};
        }
        auto term = postfix(false);
        if (!term)
            return term.error();
        return BindingConstraint{*term};
    }

    Status declaration_list(Scope& body, bool regions, bool implicit_fields, bool exported = false,
                            bool is_static = false, std::optional<std::size_t> binding_begin = {},
                            bool operand = false) {
        auto first = body.statements.size();
        bool grouped = !implicit_fields && take("{");
        if (grouped)
            use_sugar(Sugar::binding_list, previous());
        do {
            auto begin = token.span.begin;
            bool mut   = regions && take("mut");
            auto label = name();
            if (!label)
                return label.error();
            std::optional<BindingConstraint> constraint;
            if (regions) {
                constraint = binding_kind("region", begin);
            } else {
                if (take(":")) {
                    auto result = binding_constraint();
                    if (!result)
                        return result.error();
                    constraint = *result;
                }
                if (!take("="))
                    return expected("expected '='");
            }
            auto binding_operator = regions ? std::nullopt : std::optional{previous()};
            auto value = regions ? region_after_name(begin, mut, &body) : expression();
            if (!value)
                return value.error();
            body.statements.emplace_back(
                Declaration{std::move(label).value(), *value, exported, is_static, binding_operator, constraint});
            if (implicit_fields && take(","))
                return std::monostate{};
            if (!take(","))
                break;
            if (!grouped)
                use_sugar(Sugar::binding_list, previous());
            if ((grouped || implicit_fields) && token.text == "}")
                break;
        } while (true);
        if (grouped) {
            if (!take("}"))
                return expected("expected '}'");
        }
        if (!implicit_fields && take("in"))
            return single_statement_scope(body, first, binding_begin.value_or(previous().begin),
                                          exported, operand);
        if (operand)
            return std::monostate{};
        if (grouped)
            take(";");
        else if (!(implicit_fields && token.text == "}") && !take(";"))
            return expected("expected ';'");
        return std::monostate{};
    }

    Status finish_binding(Scope& body, std::size_t first, std::size_t start, bool exported,
                          bool operand) {
        if (take("in"))
            return single_statement_scope(body, first, start, exported, operand);
        if (!operand && !take(";"))
            return expected("expected ';' after binding");
        return std::monostate{};
    }

    Result<bool> postposed_region(Scope& body, std::size_t first, std::size_t start, bool operand) {
        use_sugar(Sugar::postposed_binding, token.span);
        advance(); // let
        auto mut = take("mut");
        auto initial = expression();
        if (!initial)
            return initial.error();
        if (!take("as"))
            return expected("expected 'as' after region initializer");
        auto label = name();
        if (!label)
            return label.error();
        Let region{mut, {}, *initial};
        if (take(":") && !take("_")) {
            auto type = postfix(false);
            if (!type)
                return type.error();
            region.type = *type;
        }
        const auto target = node(start, std::move(region));
        const auto constraint = binding_kind("region", start);
        body.statements.emplace_back(Declaration{std::move(*label), target, false, false,
                                                  {}, constraint});
        if (auto status = finish_binding(body, first, start, false, operand); !status)
            return status.error();
        return true;
    }

    Result<bool> statement(Scope& body, bool braced, bool members, bool operand = false) {
        std::vector<Statement> bindings;
        const auto first = body.statements.size();
        auto enclosing = std::exchange(expression_bindings, &bindings);
        auto result = statement_contents(body, braced, members, operand);
        expression_bindings = enclosing;
        if (result && !bindings.empty())
            body.statements.insert(body.statements.begin() + first,
                                   std::make_move_iterator(bindings.begin()),
                                   std::make_move_iterator(bindings.end()));
        return result;
    }

    bool starts_control(std::string_view control) const {
        return token.text == "#" &&
               tokens[index + (tokens[index + 1].text == "[" ? 2 : 1)].text == control;
    }

    Status close_control(bool closed, bool assignment) {
        if (!assignment && !take(")"))
            return expected("expected ')' after control arguments");
        if (closed && !take("]"))
            return expected("expected ']' after compiler control");
        return std::monostate{};
    }

    Status file_control(bool& has_sugars) {
        advance();
        const bool closed = take("[");
        const auto directive = token;
        advance();
        const bool assignment = closed && take("=");
        if (!assignment && !take("("))
            return expected("expected '(' after compiler control");

        if (directive.text == "isprim") {
            if (controls.isprim)
                return Diag{DiagId::duplicate_binding, directive.span, "duplicate isprim control"};
            controls.restricted = true;
            if (take("script"))
                controls.isprim = FileMode::script;
            else if (take("module"))
                controls.isprim = FileMode::module;
            else
                return expected("expected script or module in isprim control");
            if (*controls.isprim == FileMode::script && !assignment && take(",")) {
                auto label = control_label();
                if (!label)
                    return label.error();
                root_label = *label;
            }
        } else {
            if (!controls.restricted)
                return Diag{DiagId::invalid_operation, directive.span,
                            "sugar control requires isprim syntax"};
            if (has_sugars)
                return Diag{DiagId::duplicate_binding, directive.span, "duplicate sugar control"};
            has_sugars = true;
            if (!take("["))
                return expected("expected '[' to list enabled syntax sugar");
            while (token.text != "]") {
                auto sugar = find_sugar(token.text);
                if (!sugar)
                    return expected("unknown syntax sugar '" + std::string(token.text) + "'");
                if (!controls.sugars.insert(*sugar).second)
                    return expected("duplicate syntax sugar '" + std::string(token.text) + "'");
                advance();
                if (!take(","))
                    break;
            }
            if (!take("]"))
                return expected("expected ']' after syntax sugar list");
        }
        return close_control(closed, assignment);
    }

    Status export_control(Scope& body) {
        const auto start = token.span.begin;
        advance();
        const bool closed = take("[");
        if (!take("export"))
            return expected("unknown compiler control");
        if (!take("("))
            return expected("expected '(' after export");
        auto abi = name();
        if (!abi)
            return abi.error();
        if (take(")")) {
            if (closed && !take("]"))
                return expected("expected ']' after export control");
            const Span control{start, end};
            use_sugar(Sugar::export_shorthand, control);
            const auto fn_index = index + (token.text == "pub");
            if (tokens[fn_index].text != "fn" || !is_name(tokens[fn_index + 1]))
                return expected("expected a named fn after export ABI");
            const auto label = tokens[fn_index + 1];
            const auto first = body.statements.size();
            auto declaration = statement_contents(body, false, false, false);
            if (!declaration)
                return declaration.error();
            const auto* binding = body.statements.size() == first + 1
                ? std::get_if<Declaration>(&body.statements[first]) : nullptr;
            if (!binding || !binding->label || binding->label->text != label.text)
                return Diag{DiagId::invalid_operation, control,
                            "export shorthand requires a file-scope fn binding"};
            // Insert the same export record immediately after the name binding.
            const Span implicit{label.span.end, label.span.end};
            const auto target = node(implicit.begin, Name{std::string(label.text), implicit});
            parsent.nodes[static_cast<std::size_t>(target)].span = implicit;
            const auto symbol = node(implicit.begin, StringLiteral{"\"" + std::string(label.text) + "\""});
            parsent.nodes[static_cast<std::size_t>(symbol)].span = implicit;
            body.statements.emplace_back(Export{std::move(*abi), target, symbol, control, true});
            return std::monostate{};
        }
        if (!take(","))
            return expected("expected ',' after export ABI");
        auto target = expression(1, true, false);
        if (!target)
            return target.error();
        if (!take(","))
            return expected("expected ',' after export target");
        if (token.kind != TokenKind::string)
            return expected("expected an external symbol string");
        const auto symbol_begin = token.span.begin;
        std::string spelling(token.text);
        advance();
        auto symbol = node(symbol_begin, StringLiteral{std::move(spelling)});
        if (auto status = close_control(closed, false); !status)
            return status.error();
        body.statements.emplace_back(Export{std::move(*abi), *target, symbol, {start, end}});
        take(";");
        return std::monostate{};
    }

    Result<bool> statement_contents(Scope& body, bool braced, bool members, bool operand) {
        if (token.text == "#") {
            if (starts_control("isprim") || starts_control("sugar"))
                return expected("file control must appear in the file header");
            if (braced || operand)
                return expected("export control requires file scope");
            if (auto status = export_control(body); !status)
                return status.error();
            return true;
        }
        const auto first = body.statements.size();
        const auto start = token.span.begin;
        bool exported = take("pub");
        if (token.text == "fn" && tokens[index + 1].kind == TokenKind::word) {
            use_sugar(Sugar::named_entity, token.span);
            const auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            std::optional<FormGroups> parameters;
            if (token.text == "<") {
                auto parsed = form_parameters(true);
                if (!parsed)
                    return parsed.error();
                parameters = std::move(parsed).value();
            }
            bool block_body = false;
            auto fn = parse_fn(begin, &block_body);
            if (!fn)
                return fn.error();
            const auto& syntax = std::get<Fn>(parsent[*fn].as);
            const auto kind = syntax.body ? "fn" : fn_has_names(syntax) ? "fnproto" : "fntype";
            auto value = parameters ? nest_form(begin, std::move(*parameters),
                                                 kind_term(kind, label->span.end), *fn) : *fn;
            auto constraint = binding_kind(parameters ? "form" : kind, begin);
            body.statements.emplace_back(Declaration{std::move(*label), value, exported, false, {}, constraint});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported, operand);
                if (!status)
                    return status.error();
            } else if (!operand && !take(";") && !block_body && token.kind != TokenKind::end && token.text != "}") {
                return expected("expected ';' after fn definition");
            }
            return true;
        }
        if (token.text == "const" && tokens[index + 1].kind == TokenKind::word &&
            tokens[index + 2].text == "=")
        {
            const auto begin = token.span.begin;
            use_sugar(Sugar::const_binding, token.span);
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
                Declaration{std::move(label).value(), *target, exported, false, equal, BindingConstraint{}});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported, operand);
                if (!status)
                    return status.error();
            } else if (!operand && !take(";")) {
                return expected("expected ';' after const binding");
            }
            return true;
        }
        if (take("use")) {
            const auto grouped = token.text == "{" && tokens[index + 1].kind == TokenKind::word &&
                (tokens[index + 2].text == "=" || tokens[index + 2].text == ":");
            if (!grouped && !(token.kind == TokenKind::word &&
                             (tokens[index + 1].text == "=" || tokens[index + 1].text == ":"))) {
                auto target = expression();
                if (!target)
                    return target.error();
                const bool postposed = take("as");
                auto label = postposed ? std::optional<Name>{} : referenced_name(*target);
                if (postposed) {
                    use_sugar(Sugar::postposed_binding, previous());
                    auto alias = name();
                    if (!alias)
                        return alias.error();
                    label = std::move(*alias);
                }
                if (label) {
                    if (!postposed)
                        use_sugar(Sugar::inferred_binding_name, label->span);
                    body.statements.emplace_back(Declaration{std::move(label), *target, exported,
                        false, {}, postposed ? std::nullopt : std::optional{BindingConstraint{}}});
                } else {
                    body.statements.emplace_back(Import{*target, exported});
                }
                if (auto status = finish_binding(body, first, start, exported, operand); !status)
                    return status.error();
                return true;
            }
            if (auto status = declaration_list(body, false, false, exported, false, start, operand); !status)
                return status.error();
            return true;
        }
        if (token.text == "form" && tokens[index + 1].kind == TokenKind::word) {
            use_sugar(Sugar::named_entity, token.span);
            auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            bool block_body = false;
            auto form = parse_form(begin, &block_body);
            if (!form)
                return form.error();
            const auto constraint = binding_kind("form", begin);
            body.statements.emplace_back(Declaration{std::move(*label), *form, exported, false, {}, constraint});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported, operand);
                if (!status)
                    return status.error();
                return true;
            }
            if (!operand && !block_body &&
                token.kind != TokenKind::end && token.text != "}" && token.text != ";")
                return expected("expected ';' after form definition");
            if (!operand)
                take(";");
            return true;
        }
        const auto constructor = token.text;
        if (is_name(tokens[index + 1]) &&
            (constructor == "struct" || constructor == "enum" || constructor == "union" ||
             constructor == "space" || (constructor == "type" &&
                 (tokens[index + 2].text == "=" ||
                  (tokens[index + 2].text == "<" && angle_closes[index + 2] &&
                   tokens[*angle_closes[index + 2] + 1].text == "="))))) {
            use_sugar(Sugar::named_entity, token.span);
            auto begin = token.span.begin;
            advance();
            auto label = name();
            if (!label)
                return label.error();
            std::optional<FormGroups> parameters;
            if (token.text == "<") {
                auto parsed = form_parameters(true);
                if (!parsed)
                    return parsed.error();
                parameters = std::move(parsed).value();
            }
            auto value = [&]() -> Result<ParsentRef> {
                if (constructor == "struct")
                    return parse_struct(begin);
                if (constructor == "enum")
                    return parse_enum(begin);
                if (constructor == "type") {
                    if (!take("="))
                        return expected("expected '=' in named type declaration");
                    auto base = postfix(false);
                    if (!base)
                        return base.error();
                    return node(begin, Type{*base});
                }
                return parse_container(begin, constructor == "space");
            }();
            if (!value)
                return value.error();
            auto target = *value;
            if (parameters)
                target = nest_form(begin, std::move(*parameters),
                                   kind_term(std::string(constructor), label->span.end), target);
            const auto constraint = binding_kind(parameters ? "form" : std::string(constructor), begin);
            body.statements.emplace_back(Declaration{std::move(*label), target, exported, false, {}, constraint});
            if (take("in")) {
                auto status = single_statement_scope(body, first, start, exported, operand);
                if (!status)
                    return status.error();
            } else if (!operand && !take(";") && constructor == "type" &&
                       token.kind != TokenKind::end && token.text != "}") {
                return expected("expected ';' after type declaration");
            }
            return true;
        }
        if (token.text == "let") {
            const auto start_of_region = index + (tokens[index + 1].text == "mut" ? 2 : 1);
            const auto& next = tokens[start_of_region];
            if (next.kind != TokenKind::end && next.text != ":" && next.text != "=" &&
                next.text != "{" &&
                !(next.kind == TokenKind::word &&
                  (tokens[start_of_region + 1].text == ":" || tokens[start_of_region + 1].text == "=")))
                return postposed_region(body, first, start, operand);
            if (next.kind == TokenKind::word || next.text == "{") {
                use_sugar(Sugar::named_region, token.span);
                advance();
                if (auto status = declaration_list(body, true, false, exported, false, start, operand); !status)
                    return status.error();
                return true;
            }
        }
        if (exported)
            return expected("expected a binding or named constructor after pub");
        if (members && take("static")) {
            if (auto status = declaration_list(body, true, true, false, true); !status)
                return status.error();
            return true;
        }
        if (members && token.kind == TokenKind::word &&
            (tokens[index + 1].text == ":" || tokens[index + 1].text == "=") &&
            token.text != "let")
        {
            use_sugar(Sugar::field_declaration, token.span);
            if (auto status = declaration_list(body, true, true); !status)
                return status.error();
            return true;
        }
        {
            auto lhs = expression(1, true, false);
            if (!lhs)
                return lhs.error();
            auto op = statement_operator();
            if (assignment(op.text)) {
                auto item = parse_assignment(*lhs, op);
                if (!item)
                    return item.error();
                body.statements.emplace_back(std::move(item).value());
            } else if (operand) {
                body.tail = *lhs;
                return false;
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
        if (!operand && !take(";"))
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
                 spelling == "struct" || spelling == "const" || spelling == "#"))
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
            const auto sugars = sugar_errors.size();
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
            sugar_errors.resize(sugars);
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

    Result<Scope> run(std::vector<Diag>* diagnostics, FileControls* file) {
        analysis_errors = diagnostics;
        if (file)
            controls.restricted = file->restricted;
        bool has_sugars = false;
        while (starts_control("isprim") || starts_control("sugar")) {
            const auto start = index;
            const auto nodes = parsent.nodes.size();
            auto previous_controls = controls;
            const auto previous_label = root_label;
            const auto previous_sugars = has_sugars;
            if (auto status = file_control(has_sugars); !status) {
                if (!diagnostics)
                    return status.error();
                diagnostics->push_back(status.error());
                controls = std::move(previous_controls);
                root_label = previous_label;
                has_sugars = previous_sugars;
                parsent.nodes.resize(nodes);
                recover_statement(start);
            }
        }
        auto result = block(false, false, diagnostics);
        if (!result)
            return result.error();
        if (!sugar_errors.empty()) {
            if (!diagnostics)
                return std::move(sugar_errors.front());
            diagnostics->insert(diagnostics->end(), std::make_move_iterator(sugar_errors.begin()),
                                std::make_move_iterator(sugar_errors.end()));
        }
        auto root = std::move(result).value();
        root.label = root_label;
        if (file)
            *file = std::move(controls);
        return root;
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
                                 parser::Parsent& parsent, std::vector<Diag>* diagnostics,
                                 parser::FileControls* controls) {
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
    return Parser(input, parsent).run(diagnostics, controls);
}
} // namespace islang
