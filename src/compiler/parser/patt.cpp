#include "state.hpp"
#include "compiler/semantic/kind.hpp"
#include "compiler/syntax/operators.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::lexical_pattern(Token keyword) {
    std::vector<Span> operators{keyword.span, token.span};
    advance();
    struct Restore { bool& flag; bool saved; ~Restore() { flag = saved; } };
    const Restore restore{allow_external, allow_external};
    allow_external = false;
    LexicalPattern pattern;
    while (token.kind != TokenKind::end && index != angle_end && token.text != ")" &&
           token.text != ">" && token.text != ";" && token.text != "," && token.text != "=" &&
           token.text != "=>" && token.text != "}") {
        std::optional<LexicalPattern::Style> highlight;
        if (take("#")) {
            if (!take("[") || !take("highlight") || !take("("))
                return expected("expected '#[highlight(category)]' before a lexical token");
            const auto kind = parse_highlight(token.text);
            if (!kind)
                return expected("expected highlight category: keyword, type, function, variant, or operator");
            highlight = LexicalPattern::Style{*kind, token.span};
            advance();
            if (!take(")") || !take("]"))
                return expected("expected ')]' after highlight category");
        }
        if (take("$")) {
            operators.push_back(previous());
            if (token.kind == TokenKind::end || token.kind == TokenKind::invalid)
                return expected("expected a token after '$'");
            pattern.items.push_back({Lexeme{token.kind, std::string(token.text), token.span, token.line},
                                     {}, highlight});
            advance();
            continue;
        }
        if (highlight)
            return expected("expected a lexical token after highlight");
        auto term = pattern_item(false);
        if (!term)
            return term.error();
        pattern.items.push_back({{}, *term});
    }
    if (pattern.items.empty())
        return expected("expected a lexical pattern after 'patt$'");
    return node(keyword.span.begin, std::move(pattern), std::move(operators));
}

Result<ParsentRef> Parser::parse_patt(bool match_arm) {
    if (token.text == ":") {
        // Only a second colon outside groups selects a value pattern.
        for (auto i = index + 1; i < tokens.size(); ++i) {
            const auto text = tokens[i].text;
            if (group_closes[i] > i) {
                i = group_closes[i];
                continue;
            }
            if (text == "<" && angle_closes[i]) {
                i = *angle_closes[i];
                continue;
            }
            if (text == ":") {
                const auto marker = token.span;
                advance();
                auto head = type_operand();
                if (!head)
                    return head.error();
                if (!take(":"))
                    return expected("expected ':' after the value pattern type");
                auto separator = previous();
                auto body = parse_patt(true);
                if (!body)
                    return body.error();
                return node(marker.begin, PattTerm{PattSyntax::typed_value, {*body}, *head},
                            {marker, separator});
            }
            if (tokens[i].kind == TokenKind::end || text == "," || text == ")" || text == "]" ||
                text == "}" || text == ";" || text == ">" || text == "=>" || text == "=" || text == "as" || text == "|")
                break;
        }
    }
    auto first = pattern_item(match_arm);
    if (!first || token.text != "|")
        return first;
    PattTerm choice{PattSyntax::either, {*first}};
    std::vector<Span> operators;
    while (take("|")) {
        operators.push_back(previous());
        if (token.text == "..." && tokens[index + 1].text == ")") {
            advance();
            operators.push_back(previous());
            choice.kind = PattSyntax::sum;
            choice.unordered = true;
            if (choice.parts.size() == 1)
                if (const auto* term = std::get_if<PattTerm>(&parsent[*first].as);
                    term && term->kind == PattSyntax::any)
                    choice.parts.clear();
            break;
        }
        auto next = pattern_item(match_arm);
        if (!next)
            return next.error();
        choice.parts.push_back(*next);
    }
    return node(parsent[*first].span.begin, std::move(choice), std::move(operators));
}

Result<ParsentRef> Parser::pattern_item(bool match_arm, bool type_suffix,
                                       bool before_fn_body) {
    const auto begin = token.span.begin;
    auto writable = type_suffix && take("mut") ? std::optional{previous()} : std::nullopt;
    auto optional_access = writable && take("?") ? std::optional{previous()} : std::nullopt;
    const bool implicit = token.text == "as";
    Result<ParsentRef> part = implicit ? node(begin, PattTerm{PattSyntax::any})
                                      : pattern_atom(match_arm, before_fn_body);
    if (!part)
        return part.error();
    if (implicit) {
        use_sugar(Sugar::pattern_capture_omission, token.span);
        parsent.nodes.back().span.end = begin;
    }
    if (token.text == "..=" || (token.text == ".." && tokens[index + 1].text != "?")) {
        const auto* lower = std::get_if<PattTerm>(&parsent[*part].as);
        if (!lower || lower->kind != PattSyntax::exact)
            return expected("expected a constant lower bound before span separator");
        PattTerm span{PattSyntax::span, {*lower->operand}};
        span.operation = token.text;
        std::vector<Span> operators{token.span};
        advance();
        auto upper = postfix(false);
        if (!upper)
            return upper.error();
        span.parts.push_back(*upper);
        if (take("..")) {
            operators.push_back(previous());
            auto step = postfix(false);
            if (!step)
                return step.error();
            span.parts.push_back(*step);
        }
        part = node(begin, std::move(span), std::move(operators));
    }
    if (!implicit && type_suffix) {
        part = pattern_type_suffix(*part, match_arm, &writable);
        if (!part)
            return part.error();
    }
    if (type_suffix && token.text == "=" && tokens[index + 1].text == "...") {
        std::vector<Span> operators;
        if (writable)
            operators.push_back(*writable);
        if (optional_access)
            operators.push_back(*optional_access);
        operators.push_back(token.span);
        advance();
        operators.push_back(token.span);
        advance();
        PattTerm place{PattSyntax::place, {*part}};
        place.writable = writable.has_value();
        place.optional_access = optional_access.has_value();
        part = node(begin, std::move(place), std::move(operators));
    } else if (writable || optional_access) {
        return expected("expected '= ...' after writable place pattern");
    }
    if (token.text == ":")
        return expected("write 'as:' before a pattern constraint");
    if (!take("as"))
        return part;
    auto marker = previous();
    Name capture{"_", {marker.end, marker.end}};
    const bool capture_exported = !(token.text == "!" && tokens[index + 1].text == "pub");
    if (!capture_exported) {
        advance();
        advance();
        if (token.text == "_" || token.text == ":")
            return expected("expected a capture name after '!pub'");
    }
    if (token.text == ":")
        use_sugar(Sugar::pattern_capture_omission, marker);
    else {
        auto named = name();
        if (!named)
            return named.error();
        capture = std::move(*named);
    }
    if (take(":")) {
        const auto colon = previous();
        if (!take("_")) {
            auto category = category_constraint(false, true);
            auto constraint = category ? Result<ParsentRef>{*category} : postfix(false);
            if (!constraint)
                return constraint.error();
            part = node(begin, PattTerm{PattSyntax::constraint, {*part}, *constraint}, {colon});
        }
    } else {
        use_sugar(Sugar::pattern_capture_omission, marker);
    }
    PattTerm captured{PattSyntax::capture, {*part}, {}, std::move(capture)};
    captured.capture_exported = capture_exported;
    return node(begin, std::move(captured), {marker});
}

bool Parser::take_unordered_pattern() {
    if (token.text != ".." || tokens[index + 1].text != "?" ||
        token.span.end != tokens[index + 1].span.begin)
        return false;
    advance();
    advance();
    return true;
}

bool Parser::tuple_pattern_components() const {
    unsigned depth = 0;
    unsigned sums = 0;
    bool expects_item = true;
    for (auto i = index; i < tokens.size() && tokens[i].kind != TokenKind::end; ++i) {
        const auto text = tokens[i].text;
        if (depth == 0 && text == ")")
            return false;
        const bool gap = text == "..." && tokens[i - 1].text != "=" && tokens[i - 1].text != "|";
        if (depth == 0 && sums == 0 && (text == "," || gap ||
            (text == ".." && tokens[i + 1].text == "?")))
            return true;
        if (text == "(" || text == "[" || text == "{")
            ++depth;
        else if (depth && (text == ")" || text == "]" || text == "}"))
            --depth;
        else if (text == "<" && angle_closes[i])
            i = *angle_closes[i];
        else if (depth == 0 && text == "|") {
            if (expects_item)
                ++sums;
            else if (sums != 0)
                --sums;
            else
                expects_item = true;
            continue;
        }
        if (depth == 0)
            expects_item = text == "," || text == ":" || text == "=" || text == "type";
    }
    return false;
}

Result<ParsentRef> Parser::pattern_sequence(std::size_t begin, PattTerm term, bool match_arm,
                                           std::optional<Span> sum_open) {
    const bool tuple = term.kind == PattSyntax::tuple;
    const bool structure = term.kind == PattSyntax::structure;
    const bool pack = term.kind == PattSyntax::pack;
    const auto close = sum_open ? "|" : pack ? ">" : tuple || term.kind == PattSyntax::sum ||
        term.kind == PattSyntax::expr_operation ? ")" : structure ? "}" : "]";
    const bool components = !tuple || tuple_pattern_components();
    while (sum_open || token.text != close) {
        if (take_unordered_pattern()) {
            if (!term.gaps.empty())
                return expected("unordered pattern cannot contain ordered gaps");
            if (sum_open) {
                if (term.parts.empty())
                    return expected("sum pattern with no candidates requires '|...|'");
                if (token.text != close)
                    return expected("unordered rest must be last in a sum pattern");
                term.kind = PattSyntax::sum;
            }
            term.unordered = true;
            break;
        }
        if (take("...")) {
            if (sum_open && term.parts.empty() && token.text == close) {
                term.kind = PattSyntax::sum;
                term.unordered = true;
                break;
            }
            if (sum_open || term.kind == PattSyntax::sum)
                return Diag{DiagId::expected_token, previous(),
                            "write '..?' for extra sum alternatives"};
            if (term.gaps.empty() || term.gaps.back() != term.parts.size())
                term.gaps.push_back(term.parts.size());
            if (term.rest_capture && term.gaps.size() != 1)
                return expected("rest capture requires a single positional gap");
            if (take("as")) {
                if (structure || term.gaps.size() != 1 || term.rest_capture)
                    return expected("rest capture requires a single positional gap");
                auto capture = name();
                if (!capture)
                    return capture.error();
                term.rest_capture = std::move(*capture);
            }
            if (take(","))
                continue;
            break;
        }
        if (structure) {
            if (is_name(token) && token.text != "_" && tokens[index + 1].text == ":") {
                auto field = name();
                if (!field)
                    return field.error();
                advance();
                term.fields.push_back(std::move(*field));
            } else {
                if (token.kind == TokenKind::digits)
                    return expected("expected field name or positional pattern");
                term.fields.push_back({});
            }
        }
        if ((tuple && components) || pack) {
            PattTerm::TupleSelector selector;
            auto following = index + 1;
            if (token.kind == TokenKind::digits && tokens[following].span.begin == token.span.end &&
                std::ranges::any_of(numeric_types, [&](auto type) {
                    return number_name(type) == tokens[following].text;
                }))
                ++following;
            if (tokens[following].text == ":" && is_name(token) && token.text != "_") {
                selector.name = take_name();
                advance();
            } else if (tokens[following].text == ":" && token.kind == TokenKind::digits) {
                const auto start = token.span.begin;
                auto value = primary(false);
                if (!value)
                    return value.error();
                selector.pattern = node(start, PattTerm{PattSyntax::exact, {}, *value});
                advance();
            } else if (token.text == "(") {
                auto offset = index + 1;
                if (tokens[offset].text == "_")
                    ++offset;
                auto end = offset;
                if (tokens[offset].text == "as" && is_name(tokens[offset + 1])) {
                    end = offset + 2;
                    if (tokens[end].text == ":") {
                        unsigned depth = 1;
                        for (++end; tokens[end].kind != TokenKind::end; ++end) {
                            if (tokens[end].text == "(")
                                ++depth;
                            else if (tokens[end].text == ")" && --depth == 0)
                                break;
                        }
                    }
                }
                if (end != offset && tokens[end].text == ")" && tokens[end + 1].text == ":") {
                    auto capture = pattern_atom(match_arm);
                    if (!capture)
                        return capture.error();
                    selector.pattern = *capture;
                    advance();
                }
            }
            term.tuple_selectors.push_back(std::move(selector));
        }
        auto item = sum_open ? pattern_item(match_arm) : parse_patt(match_arm);
        if (!item)
            return item.error();
        if (!components && tuple && take(")"))
            return node(begin, Group{*item});
        term.parts.push_back(*item);
        if (take("...")) {
            if (structure || sum_open || term.kind == PattSyntax::sum)
                return expected("repetition requires a positional sequence");
            term.repeats.push_back(term.parts.size() - 1);
        }
        if (!take(","))
            break;
    }
    if (!take(close))
        return expected(std::string("expected '") + close + "' after pattern");
    if (sum_open)
        return node(begin, std::move(term), {*sum_open, previous()});
    return node(begin, std::move(term));
}

Result<ParsentRef> Parser::pattern_bindings(std::size_t begin, Kind kind, std::string_view close) {
    PattTerm term{PattSyntax::bindings};
    term.binding_kind = kind;
    while (token.text != close) {
        if (take_unordered_pattern()) {
            if (!term.gaps.empty())
                return expected("unordered pattern cannot contain ordered gaps");
            term.unordered = true;
            break;
        }
        if (take("...")) {
            if (term.gaps.empty() || term.gaps.back() != term.parts.size())
                term.gaps.push_back(term.parts.size());
            if (take(";"))
                continue;
            break;
        }
        if (token.text == "_") {
            const auto start = token.span.begin;
            advance();
            term.fields.push_back({});
            term.binding_constraints.push_back({});
            term.tuple_selectors.push_back({});
            term.parts.push_back(node(start, PattTerm{PattSyntax::any}));
            if (!take(";"))
                return expected("expected ';' after binding wildcard");
            continue;
        }
        const bool exported = take("pub");
        if (exported && kind != Kind::space)
            return expected("'pub' in this pattern is reserved for space members");
        if (!take("use"))
            return expected("expected 'use' in a binding pattern");
        Name member;
        PattTerm::TupleSelector selector;
        if (token.text == "(" && kind == Kind::space) {
            auto parsed = pattern_atom(false);
            if (!parsed)
                return parsed.error();
            selector.pattern = *parsed;
        } else {
            auto parsed = name();
            if (!parsed)
                return parsed.error();
            member = std::move(*parsed);
        }
        std::optional<ParsentRef> constraint;
        if (take(":")) {
            auto parsed = constraint_operand();
            if (!parsed)
                return parsed.error();
            constraint = *parsed;
        }
        if (!take("="))
            return expected("expected '=' after pattern binding name");
        auto part = parse_patt();
        if (!part)
            return part.error();
        if (!take(";"))
            return expected("expected ';' after pattern binding");
        term.fields.push_back(std::move(member));
        term.tuple_selectors.push_back(std::move(selector));
        term.binding_constraints.push_back(constraint);
        term.parts.push_back(*part);
    }
    if (!take(close))
        return expected("expected closing delimiter after binding pattern");
    return node(begin, std::move(term));
}

Result<ParsentRef> Parser::pattern_initializers(std::size_t begin, ParsentRef type, bool match_arm) {
    PattTerm term{PattSyntax::construction, {}, type};
    std::vector<Span> operators;
    while (token.text != "}") {
        if (take("...")) {
            if (term.gaps.empty() || term.gaps.back() != term.parts.size())
                term.gaps.push_back(term.parts.size());
            if (take(";"))
                continue;
            break;
        }
        if (!take("_") || !take("."))
            return expected("expected '_.field' in a constructor pattern");
        operators.push_back(previous());
        auto field = postfix(false);
        if (!field)
            return field.error();
        if (!take("="))
            return expected("expected '=' after constructor field");
        operators.push_back(previous());
        auto input = parse_patt(match_arm);
        if (!input)
            return input.error();
        term.initialization_targets.push_back(*field);
        term.parts.push_back(*input);
        if (!take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected ';' or '}' after constructor initializer pattern");
    return node(begin, std::move(term), std::move(operators));
}

Result<ParsentRef> Parser::pattern_type_suffix(ParsentRef base, bool match_arm,
                                               std::optional<Span>* writable) {
    const auto begin = parsent[base].span.begin;
    std::vector<ParsentRef> bounds;
    auto finish_bounds = [&] {
        for (auto it = bounds.rbegin(); it != bounds.rend(); ++it)
            base = node(begin, PattTerm{PattSyntax::array_type, {base, *it}});
        bounds.clear();
    };
    auto target_mut = writable ? *writable : std::nullopt;
    bool modified_pointer = false;
    for (;;) {
        if ((token.text == "*" && token.span.begin == previous().end) ||
            (token.text == "mut" && tokens[index + 1].text == "*")) {
            finish_bounds();
            const auto result_mut = take("mut") ? std::optional{previous()} : std::nullopt;
            std::vector<Span> operators{token.span};
            if (target_mut)
                operators.insert(operators.begin(), *target_mut);
            advance();
            PattTerm pointer{PattSyntax::pointer_type, {base}};
            pointer.writable = target_mut.has_value();
            base = node(begin, std::move(pointer), std::move(operators));
            modified_pointer = true;
            target_mut = result_mut;
            continue;
        }
        if (modified_pointer && target_mut)
            break;
        if (token.text != "[" && !(token.text == "^" && tokens[index + 1].text == "["))
            break;
        const auto reversed = take("^");
        if (reversed)
            use_sugar(Sugar::array_reversal, previous());
        advance();
        if (bounds.empty() && !reversed && take("]")) {
            base = node(begin, PattTerm{PattSyntax::slice_type, {base}});
            continue;
        }
        const auto first = bounds.size();
        for (;;) {
            auto bound = parse_patt(match_arm);
            if (!bound)
                return bound.error();
            bounds.push_back(*bound);
            if (!take(";"))
                break;
            use_sugar(Sugar::array_groups, previous());
        }
        if (!take("]"))
            return expected("expected ']' after array type pattern");
        if (reversed)
            std::reverse(bounds.begin() + first, bounds.end());
    }
    finish_bounds();
    if (modified_pointer) {
        if (target_mut)
            return Diag{DiagId::invalid_operation, *target_mut,
                        "mut must qualify the target of a pointer"};
        if (writable)
            writable->reset();
    }
    return base;
}

Result<ParsentRef> Parser::operator_pattern() {
    const auto begin = token.span.begin;
    advance(); // patt
    const auto marker = token.span;
    advance(); // :
    auto term = pattern_expr();
    if (!term)
        return term.error();
    return node(begin, PattTerm{PattSyntax::expr, {*term}}, {marker});
}

Result<ParsentRef> Parser::pattern_expr(int minimum) {
    const auto begin = token.span.begin;
    Result<ParsentRef> left = [&]() -> Result<ParsentRef> {
        if (!take("("))
            return pattern_item(false, false);
        if (token.text == ")" || tuple_pattern_components())
            return pattern_sequence(begin, PattTerm{PattSyntax::tuple}, false);
        auto part = pattern_expr();
        if (!part)
            return part.error();
        if (!take(")"))
            return expected("expected ')' in expression pattern");
        return node(begin, Group{*part});
    }();
    if (!left)
        return left.error();
    while (token.text == "." || token.text == "[" || token.text == "(") {
        const auto op = token;
        advance();
        if (op.text == "(") {
            PattTerm arguments{PattSyntax::expr_operation};
            arguments.operation = "arguments";
            auto args = pattern_sequence(op.span.begin, std::move(arguments), false);
            if (!args)
                return args.error();
            PattTerm call{PattSyntax::expr_operation, {*left, *args}};
            call.operation = "(";
            left = node(begin, std::move(call), {op.span});
            continue;
        }
        auto right = op.text == "[" ? parse_patt() : pattern_item(false, false);
        if (!right)
            return right.error();
        if (op.text == "[" && !take("]"))
            return expected("expected ']' in expression pattern");
        PattTerm term{PattSyntax::expr_operation, {*left, *right}};
        term.operation = op.text;
        left = node(begin, std::move(term), {op.span});
    }
    for (;;) {
        auto op = token;
        if (op.text == ">" && tokens[index + 1].text == ">" &&
            op.span.end == tokens[index + 1].span.begin) {
            op.text = ">>";
            op.span.end = tokens[index + 1].span.end;
        }
        const auto precedence = op.text == "=" ? 1 : 1 + binary_precedence(op.text);
        if ((op.text != "=" && !binary_precedence(op.text)) || precedence < minimum)
            break;
        advance();
        if (op.text == ">>")
            advance();
        auto right = pattern_expr(precedence + (op.text == "=" ? 0 : 1));
        if (!right)
            return right.error();
        PattTerm term{PattSyntax::expr_operation, {*left, *right}};
        term.operation = op.text;
        left = node(begin, std::move(term), {op.span});
    }
    return left;
}

Result<ParsentRef> Parser::pattern_signature(std::size_t begin, bool form) {
    PattTerm term{PattSyntax::signature};
    const auto close = form ? ">" : ")";
    bool named = false;
    while (token.text != close) {
        if (take("...")) {
            term.gaps.push_back(term.parts.size());
            break;
        }
        PattTerm::TupleSelector selector;
        Name label;
        bool grouped_slot = false;
        if (token.text == "(") {
            std::size_t depth = 1;
            for (auto i = index + 1; tokens[i].kind != TokenKind::end && depth; ++i) {
                if (tokens[i].text == "(")
                    ++depth;
                else if (tokens[i].text == ")")
                    --depth;
                else if (depth == 1 && tokens[i].text == ":" && tokens[index + 1].text == "(") {
                    grouped_slot = true;
                    break;
                }
            }
        }
        if (grouped_slot)
            advance();
        if (is_name(token) && tokens[index + 1].text == ":") {
            label = take_name();
            named = true;
            advance();
        }
        if (label.text.empty() && token.text == "(") {
            auto next = index;
            std::size_t depth = 0;
            do {
                if (tokens[next].text == "(")
                    ++depth;
                else if (tokens[next].text == ")")
                    --depth;
                ++next;
            } while (depth && tokens[next].kind != TokenKind::end);
            if (tokens[next].text == ":") {
                auto candidate = pattern_atom(false);
                if (!candidate)
                    return candidate.error();
                selector.pattern = *candidate;
                advance();
                named = true;
            }
        }
        term.fields.push_back(std::move(label));
        term.tuple_selectors.push_back(std::move(selector));
        auto category = form ? category_constraint(false, true) : std::nullopt;
        auto part = category ? node(parsent[*category].span.begin,
                                    PattTerm{PattSyntax::exact, {}, *category})
                             : parse_patt();
        if (!part)
            return part.error();
        term.parts.push_back(*part);
        if (grouped_slot && !take(")"))
            return expected("expected ')' after parameter slot pattern");
        if (take("..."))
            term.repeats.push_back(term.parts.size() - 1);
        if (!take(","))
            break;
    }
    if (!take(close))
        return expected("expected closing delimiter after signature pattern");
    if (take(":")) {
        auto category = form ? category_constraint(false, true) : std::nullopt;
        auto result = category ? node(parsent[*category].span.begin,
                                      PattTerm{PattSyntax::exact, {}, *category})
                               : pattern_item(false, true, !form);
        if (!result)
            return result.error();
        term.parts.push_back(*result);
        term.tuple_selectors.push_back({});
    }
    bool body = false;
    if (!form && token.text == "{" && tokens[index + 1].text == "..." &&
        tokens[index + 2].text == "}") {
        advance();
        advance();
        advance();
        body = true;
    }
    if (form)
        term.signature_kind = Kind::form;
    else if (body)
        term.signature_kind = Kind::fn;
    else if (named)
        term.signature_kind = Kind::fnproto;
    else if (!term.fields.empty() || term.gaps.empty())
        term.signature_kind = Kind::fntype;
    return node(begin, std::move(term));
}

Result<ParsentRef> Parser::pattern_concept(std::size_t begin) {
    PattTerm term{PattSyntax::concept_structure};
    std::vector<Span> operators;
    while (token.text != "}") {
        if (take("...")) {
            term.gaps.push_back(term.parts.size());
            take(",");
            break;
        }
        auto subject = parse_patt();
        if (!subject)
            return subject.error();
        const bool exact = take("<=>");
        if (!exact && !take("=>"))
            return expected("expected '=>' or '<=>' in a concept pattern");
        operators.push_back(previous());
        auto category = category_constraint(false, true);
        auto constraint = category ? node(parsent[*category].span.begin,
                                          PattTerm{PattSyntax::exact, {}, *category})
                                   : parse_patt();
        if (!constraint)
            return constraint.error();
        term.parts.push_back(*subject);
        term.parts.push_back(*constraint);
        term.relations.push_back(exact);
        if (!take(",") && !take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after concept pattern");
    return node(begin, std::move(term), std::move(operators));
}

Result<ParsentRef> Parser::pattern_atom(bool match_arm, bool before_fn_body) {
    const auto begin = token.span.begin;
    if (take("_")) {
        const bool fn_body = before_fn_body && token.text == "{" &&
            tokens[index + 1].text == "..." && tokens[index + 2].text == "}";
        if (fn_body || pattern_form_result == boundary() || !take("{"))
            return node(begin, PattTerm{PattSyntax::any});
        PattTerm inputs{PattSyntax::construction};
        while (token.text != "}") {
            if (take("...")) {
                if (inputs.gaps.empty() || inputs.gaps.back() != inputs.parts.size())
                    inputs.gaps.push_back(inputs.parts.size());
            } else {
                auto input = parse_patt(match_arm);
                if (!input)
                    return input.error();
                inputs.parts.push_back(*input);
            }
            if (!take(";"))
                break;
        }
        if (!take("}"))
            return expected("expected ';' or '}' after constructor input pattern");
        return node(begin, std::move(inputs));
    }
    if (take("|"))
        return pattern_sequence(begin, PattTerm{PattSyntax::either}, match_arm, previous());
    if (is_patt_keyword(token.text) && tokens[index + 1].text == "_" &&
        tokens[index + 2].text != "as") {
        const auto keyword = token.span;
        advance();
        advance();
        return node(begin, PattTerm{PattSyntax::pattern}, {keyword});
    }
    if (token.text != "const")
        if (auto keyword = category_constraint(pattern_form_result == boundary(), true))
            return node(begin, PattTerm{PattSyntax::category, {}, *keyword});
    if (is_patt_keyword(token.text)) {
        const auto keyword = token.span;
        advance();
        auto description = pattern_atom(match_arm);
        if (!description)
            return description.error();
        description = pattern_type_suffix(*description, match_arm);
        if (!description)
            return description.error();
        if (!take("as"))
            return expected("expected 'as' in pattern structure");
        PattTerm term{PattSyntax::pattern_structure, {*description}};
        if (token.text == "!" && tokens[index + 1].text == "pub") {
            advance();
            advance();
            term.capture_exported = false;
            if (token.text == "_" || token.text == ":")
                return expected("expected a capture name after '!pub'");
        }
        if (token.text != ":") {
            auto label = name();
            if (!label)
                return label.error();
            term.operation = std::move(label->text);
        }
        if (take(":")) {
            auto constraint = pattern_atom(match_arm);
            if (!constraint)
                return constraint.error();
            constraint = pattern_type_suffix(*constraint, match_arm);
            if (!constraint)
                return constraint.error();
            term.parts.push_back(*constraint);
        }
        return node(begin, std::move(term), {keyword});
    }
    if (take("use")) {
        auto name = pattern_item(match_arm);
        if (!name)
            return name.error();
        if (!take("="))
            return expected("expected '=' after the name pattern");
        auto target = pattern_item(match_arm);
        if (!target)
            return target.error();
        return node(begin, PattTerm{PattSyntax::name_binding, {*name, *target}});
    }
    if (take("space")) {
        if (!take("{"))
            return expected("expected '{' after 'space' in pattern");
        return pattern_bindings(begin, Kind::space, "}");
    }
    if ((token.text == "fn" && tokens[index + 1].text == "(") ||
        (token.text == "form" && tokens[index + 1].text == "<")) {
        const bool form = token.text == "form";
        advance();
        advance();
        return pattern_signature(begin, form);
    }
    if (token.text == "concept" && tokens[index + 1].text == "{") {
        advance();
        advance();
        return pattern_concept(begin);
    }
    if (take("type")) {
        auto base = pattern_atom(match_arm, before_fn_body);
        if (!base)
            return base.error();
        base = pattern_type_suffix(*base, match_arm);
        if (!base)
            return base.error();
        return node(begin, PattTerm{PattSyntax::nominal, {*base}});
    }
    if (token.text == "sum" && tokens[index + 1].text == "(" &&
        token.span.end != tokens[index + 1].span.begin) {
        advance();
        advance();
        return pattern_sequence(begin, PattTerm{PattSyntax::sum}, match_arm);
    }
    if (token.text == ":" || (token.text == "expr" &&
        (tokens[index + 1].text == "_" || (tokens[index + 1].text == "(" &&
         token.span.end != tokens[index + 1].span.begin)))) {
        const auto marker = token.span;
        advance();
        if (take("_"))
            return node(begin, PattTerm{PattSyntax::expr}, {marker});
        if (!take("("))
            return expected("expected '_' or '(' after expression pattern marker");
        const auto opening = previous();
        if (token.text == ")" || tuple_pattern_components()) {
            auto term = pattern_sequence(opening.begin, PattTerm{PattSyntax::tuple}, false);
            if (!term)
                return term.error();
            return node(begin, PattTerm{PattSyntax::expr, {*term}}, {marker});
        }
        auto term = pattern_expr();
        if (!term)
            return term.error();
        if (!take(")"))
            return expected("expected ')' after expression pattern");
        return node(begin, PattTerm{PattSyntax::expr, {*term}}, {marker});
    }
    if (token.text == "(" && tokens[index + 1].text == ")" && tokens[index + 2].text == "!") {
        auto unit = primary(false);
        if (!unit)
            return unit.error();
        const auto op = token;
        advance();
        auto type = apply_unary(op, *unit, begin, false, {op.span});
        return node(begin, PattTerm{PattSyntax::exact, {}, type});
    }
    if (take("("))
        return pattern_sequence(begin, PattTerm{PattSyntax::tuple}, match_arm);
    if (take("<"))
        return pattern_sequence(begin, PattTerm{PattSyntax::pack}, match_arm);
    if (take("["))
        return pattern_sequence(begin, PattTerm{PattSyntax::array}, match_arm);
    if (take("struct")) {
        if (!take("{"))
            return expected("expected '{' after 'struct' in pattern");
        auto first = index;
        while ((tokens[first].text == "..." || tokens[first].text == "_") &&
               tokens[first + 1].text == ";")
            first += 2;
        if (first != index || tokens[first].text == "use" || tokens[first].text == "pub")
            return pattern_bindings(begin, Kind::structure, "}");
        return pattern_sequence(begin, PattTerm{PattSyntax::structure}, match_arm);
    }
    if ((token.text == "enum" || token.text == "union") && tokens[index + 1].text == "{" &&
        (tokens[index + 2].text == "use" || tokens[index + 2].text == "..." ||
         tokens[index + 2].text == "_" || tokens[index + 2].text == "..")) {
        const auto kind = token.text == "enum" ? Kind::enumeration : Kind::union_;
        advance();
        advance();
        return pattern_bindings(begin, kind, "}");
    }
    const bool constant = take("const");
    if (take("{")) {
        PattTerm block{constant ? PattSyntax::constscope : PattSyntax::scope};
        while (token.text != "}") {
            if (take("...")) {
                block.gaps.push_back(block.parts.size());
                if (!take(";"))
                    break;
                continue;
            }
            auto part = parse_patt(match_arm);
            if (!part)
                return part.error();
            block.parts.push_back(*part);
            if (!take(";")) {
                block.operation = "tail";
                break;
            }
        }
        if (!take("}"))
            return expected("expected '}' after scope pattern");
        if (block.parts.empty() && block.gaps.empty())
            return expected("expected '{ ... }' scope pattern");
        if (constant && !block.parts.empty() &&
            (block.operation != "tail" || block.parts.size() != 1 || block.gaps != std::vector<std::size_t>{0}))
            return expected("expected 'const { ...; P }' to check a computed constscope result");
        return node(begin, std::move(block));
    }
    if (constant) {
        if (!take("_"))
            return expected("expected '_' in a constant value pattern");
        return node(begin, PattTerm{PattSyntax::literal});
    }
    if (take("let")) {
        PattTerm region{PattSyntax::region};
        region.writable = take("mut");
        region.optional_access = region.writable && take("?");
        if (take(":")) {
            auto type = pattern_atom(false);
            if (!type)
                return type.error();
            type = pattern_type_suffix(*type, false);
            if (!type)
                return type.error();
            region.parts.push_back(*type);
            const bool optional = token.text == "(" && tokens[index + 1].text == "=";
            if (optional)
                advance();
            if (take("=")) {
                auto initial = optional ? parse_patt(match_arm) : pattern_item(match_arm);
                if (!initial)
                    return initial.error();
                if (optional && (!take(")") || !take("?")))
                    return expected("expected ')?' after optional region initializer");
                region.optional_initial = optional;
                region.parts.push_back(*initial);
            }
        }
        return node(begin, std::move(region));
    }
    auto ref = is_name(token) || token.text == "::" ? path(take("::")) : primary(false);
    if (!ref)
        return ref.error();
    if (token.text == "<")
        if (auto applied = try_form_application(*ref, begin))
            ref = *applied;
    const bool fn_body = before_fn_body && token.text == "{" &&
        tokens[index + 1].text == "..." && tokens[index + 2].text == "}";
    if (!fn_body && take("{")) {
        if ((token.text == "_" && tokens[index + 1].text == ".") ||
            (token.text == "..." && tokens[index + 1].text == ";"))
            return pattern_initializers(begin, *ref, match_arm);
        return pattern_sequence(begin, PattTerm{PattSyntax::structure, {}, *ref}, match_arm);
    }
    if ((token.text == "(" && tokens[index + 1].text == "=") || !take("("))
        return node(begin, PattTerm{PattSyntax::exact, {}, *ref});

    PattTerm variant{PattSyntax::variant, {}, *ref};
    if (token.text != ")") {
        if (match_arm && is_name(token) && token.text != "_" && tokens[index + 1].text == ")") {
            auto capture = take_name();
            use_sugar(Sugar::pattern_capture_omission, capture.span);
            const auto start = capture.span.begin;
            auto any = node(start, PattTerm{PattSyntax::any});
            parsent.nodes.back().span.end = start;
            PattTerm binding{PattSyntax::capture, {any}, {}, std::move(capture)};
            binding.legacy_capture = true;
            variant.parts.push_back(node(start, std::move(binding)));
        } else {
            auto item = parse_patt(match_arm);
            if (!item)
                return item.error();
            variant.parts.push_back(*item);
        }
    }
    if (!take(")"))
        return expected("expected ')' after variant pattern");
    return node(begin, std::move(variant));
}

} // namespace islang::parser
