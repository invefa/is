#include "state.hpp"
#include "compiler/semantic/kind.hpp"
#include "compiler/syntax/operators.hpp"
#include <algorithm>
#include <utility>

namespace islang::parser {
Result<ParsentRef> Parser::parse_pattern(bool match_arm) {
    auto first = pattern_item(match_arm);
    if (!first || token.text != "|")
        return first;
    PatternTerm choice{PatternSyntax::either, {*first}};
    std::vector<Span> operators;
    while (take("|")) {
        operators.push_back(previous());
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
    const bool implicit = token.text == "as";
    Result<ParsentRef> part = implicit ? node(begin, PatternTerm{PatternSyntax::any})
                                      : pattern_atom(match_arm, before_fn_body);
    if (!part)
        return part.error();
    if (implicit) {
        use_sugar(Sugar::pattern_capture_omission, token.span);
        parsent.nodes.back().span.end = begin;
    }
    if (!implicit && type_suffix) {
        part = pattern_type_suffix(*part, match_arm);
        if (!part)
            return part.error();
    }
    auto qualify = [&]() -> Status {
        if (take(":")) {
            auto colon = previous();
            auto category = category_constraint(false, true);
            auto constraint = category ? Result<ParsentRef>{*category} : postfix(false);
            if (!constraint)
                return constraint.error();
            part = node(begin, PatternTerm{PatternSyntax::constraint, {*part}, *constraint}, {colon});
        }
        return std::monostate{};
    };
    if (auto status = qualify(); !status)
        return status.error();
    if (!take("as"))
        return part;
    auto marker = previous();
    Name capture{"_", {marker.end, marker.end}};
    if (token.text == ":")
        use_sugar(Sugar::pattern_capture_omission, marker);
    else {
        auto named = name();
        if (!named)
            return named.error();
        capture = std::move(*named);
    }
    if (token.text == ":") {
        if (!implicit && capture.text != "_")
            use_sugar(Sugar::pattern_capture_omission, token.span);
        if (auto status = qualify(); !status)
            return status.error();
    }
    return node(begin, PatternTerm{PatternSyntax::capture, {*part}, {}, std::move(capture)}, {marker});
}

bool Parser::take_unordered_pattern() {
    if (token.text != ".." || tokens[index + 1].text != "?" ||
        token.span.end != tokens[index + 1].span.begin)
        return false;
    advance();
    advance();
    return true;
}

Result<ParsentRef> Parser::pattern_sequence(std::size_t begin, PatternTerm term, bool match_arm,
                                           std::optional<Span> sum_open) {
    const bool tuple = term.kind == PatternSyntax::tuple;
    const bool structure = term.kind == PatternSyntax::structure;
    const bool pack = term.kind == PatternSyntax::pack;
    const auto close = sum_open ? "|" : pack ? ">" : tuple || term.kind == PatternSyntax::sum ||
        term.kind == PatternSyntax::expr_operation ? ")" : structure ? "}" : "]";
    bool components = !tuple;
    if (tuple) {
        unsigned depth = 0;
        unsigned sums = 0;
        bool expects_item = true;
        for (auto i = index; i < tokens.size() && tokens[i].kind != TokenKind::end; ++i) {
            const auto text = tokens[i].text;
            if (depth == 0 && text == ")")
                break;
            if (depth == 0 && sums == 0 && (text == "," || text == "..." || text == "..")) {
                components = true;
                break;
            }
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
    }
    while (sum_open || token.text != close) {
        if (take_unordered_pattern()) {
            if (!term.gaps.empty())
                return expected("unordered pattern cannot contain ordered gaps");
            term.unordered = true;
            break;
        }
        if (take("...")) {
            if (term.kind == PatternSyntax::sum)
                return Diag{DiagId::expected_token, previous(),
                            "write '..?' for extra sum alternatives"};
            if (term.gaps.empty() || term.gaps.back() != term.parts.size())
                term.gaps.push_back(term.parts.size());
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
            PatternTerm::TupleSelector selector;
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
                selector.pattern = node(start, PatternTerm{PatternSyntax::exact, {}, *value});
                advance();
            } else if (token.text == "(") {
                auto offset = index + 1;
                if (tokens[offset].text == "_")
                    ++offset;
                if (tokens[offset].text == "as" && is_name(tokens[offset + 1]) &&
                    tokens[offset + 2].text == ")" && tokens[offset + 3].text == ":") {
                    auto capture = pattern_atom(match_arm);
                    if (!capture)
                        return capture.error();
                    selector.pattern = *capture;
                    advance();
                }
            }
            term.tuple_selectors.push_back(std::move(selector));
        }
        auto item = sum_open ? pattern_item(match_arm) : parse_pattern(match_arm);
        if (!item)
            return item.error();
        if (!components && tuple && take(")"))
            return node(begin, Group{*item});
        term.parts.push_back(*item);
        if (take("...")) {
            if (structure || term.kind == PatternSyntax::sum)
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
    PatternTerm term{PatternSyntax::bindings};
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
            term.parts.push_back(node(start, PatternTerm{PatternSyntax::any}));
            if (!take(";"))
                return expected("expected ';' after binding wildcard");
            continue;
        }
        if (!take("use"))
            return expected("expected 'use' in a binding pattern");
        auto member = name();
        if (!member)
            return member.error();
        std::optional<ParsentRef> constraint;
        if (take(":")) {
            auto parsed = constraint_operand();
            if (!parsed)
                return parsed.error();
            constraint = *parsed;
        }
        if (!take("="))
            return expected("expected '=' after pattern binding name");
        auto part = parse_pattern();
        if (!part)
            return part.error();
        if (!take(";"))
            return expected("expected ';' after pattern binding");
        term.fields.push_back(std::move(*member));
        term.binding_constraints.push_back(constraint);
        term.parts.push_back(*part);
    }
    if (!take(close))
        return expected("expected closing delimiter after binding pattern");
    return node(begin, std::move(term));
}

Result<ParsentRef> Parser::pattern_initializers(std::size_t begin, ParsentRef type, bool match_arm) {
    PatternTerm term{PatternSyntax::construction, {}, type};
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
        auto input = parse_pattern(match_arm);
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

Result<ParsentRef> Parser::pattern_type_suffix(ParsentRef base, bool match_arm) {
    const auto begin = parsent[base].span.begin;
    std::vector<ParsentRef> bounds;
    auto finish_bounds = [&] {
        for (auto it = bounds.rbegin(); it != bounds.rend(); ++it)
            base = node(begin, PatternTerm{PatternSyntax::array_type, {base, *it}});
        bounds.clear();
    };
    for (;;) {
        if (token.text == "*" && token.span.begin == previous().end) {
            finish_bounds();
            advance();
            base = node(begin, PatternTerm{PatternSyntax::pointer_type, {base}}, {previous()});
            continue;
        }
        if (token.text != "[" && !(token.text == "^" && tokens[index + 1].text == "["))
            break;
        const auto reversed = take("^");
        if (reversed)
            use_sugar(Sugar::array_reversal, previous());
        advance();
        if (bounds.empty() && !reversed && take("]")) {
            base = node(begin, PatternTerm{PatternSyntax::slice_type, {base}});
            continue;
        }
        const auto first = bounds.size();
        for (;;) {
            auto bound = parse_pattern(match_arm);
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
    return base;
}

Result<ParsentRef> Parser::pattern_expr(int minimum) {
    const auto begin = token.span.begin;
    Result<ParsentRef> left = [&]() -> Result<ParsentRef> {
        if (!take("("))
            return pattern_item(false, false);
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
            PatternTerm arguments{PatternSyntax::expr_operation};
            arguments.operation = "arguments";
            auto args = pattern_sequence(op.span.begin, std::move(arguments), false);
            if (!args)
                return args.error();
            PatternTerm call{PatternSyntax::expr_operation, {*left, *args}};
            call.operation = "(";
            left = node(begin, std::move(call), {op.span});
            continue;
        }
        auto right = op.text == "[" ? parse_pattern() : pattern_item(false, false);
        if (!right)
            return right.error();
        if (op.text == "[" && !take("]"))
            return expected("expected ']' in expression pattern");
        PatternTerm term{PatternSyntax::expr_operation, {*left, *right}};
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
        PatternTerm term{PatternSyntax::expr_operation, {*left, *right}};
        term.operation = op.text;
        left = node(begin, std::move(term), {op.span});
    }
    return left;
}

Result<ParsentRef> Parser::pattern_signature(std::size_t begin, bool form) {
    PatternTerm term{PatternSyntax::signature};
    const auto close = form ? ">" : ")";
    bool named = false;
    while (token.text != close) {
        if (take("...")) {
            term.gaps.push_back(term.parts.size());
            break;
        }
        PatternTerm::TupleSelector selector;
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
                                    PatternTerm{PatternSyntax::exact, {}, *category})
                             : parse_pattern();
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
                                      PatternTerm{PatternSyntax::exact, {}, *category})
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
    term.signature_kind = form ? Kind::form : body ? Kind::fn :
                          named ? Kind::fnproto : Kind::fntype;
    return node(begin, std::move(term));
}

Result<ParsentRef> Parser::pattern_concept(std::size_t begin) {
    PatternTerm term{PatternSyntax::concept_structure};
    std::vector<Span> operators;
    while (token.text != "}") {
        if (take("...")) {
            term.gaps.push_back(term.parts.size());
            take(",");
            break;
        }
        auto subject = parse_pattern();
        if (!subject)
            return subject.error();
        const bool exact = take("<=>");
        if (!exact && !take("=>"))
            return expected("expected '=>' or '<=>' in a concept pattern");
        operators.push_back(previous());
        auto category = category_constraint(false, true);
        auto constraint = category ? node(parsent[*category].span.begin,
                                          PatternTerm{PatternSyntax::exact, {}, *category})
                                   : parse_pattern();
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
        if (fn_body || token.text != "{" || tokens[index + 1].text != "...")
            return node(begin, PatternTerm{PatternSyntax::any});
        advance();
        advance();
        take(";");
        if (!take("}"))
            return expected("expected '}' after constructor category pattern");
        return node(begin, PatternTerm{PatternSyntax::construction});
    }
    if (take("|"))
        return pattern_sequence(begin, PatternTerm{PatternSyntax::sum}, match_arm, previous());
    if (is_pattern_keyword(token.text) && tokens[index + 1].text == "_") {
        const auto keyword = token.span;
        advance();
        advance();
        return node(begin, PatternTerm{PatternSyntax::pattern}, {keyword});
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
        return node(begin, PatternTerm{PatternSyntax::name_binding, {*name, *target}});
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
        return node(begin, PatternTerm{PatternSyntax::nominal, {*base}});
    }
    if (token.text == "sum" && tokens[index + 1].text == "(" &&
        token.span.end != tokens[index + 1].span.begin) {
        advance();
        advance();
        return pattern_sequence(begin, PatternTerm{PatternSyntax::sum}, match_arm);
    }
    if (token.text == "expr" && tokens[index + 1].text == "_") {
        const auto keyword = token.span;
        advance();
        advance();
        return node(begin, PatternTerm{PatternSyntax::expr}, {keyword});
    }
    if (token.text == "expr" && tokens[index + 1].text == "(" &&
        token.span.end != tokens[index + 1].span.begin) {
        const auto keyword = token.span;
        advance();
        advance();
        auto term = pattern_expr();
        if (!term)
            return term.error();
        if (!take(")"))
            return expected("expected ')' after expression pattern");
        return node(begin, PatternTerm{PatternSyntax::expr, {*term}}, {keyword});
    }
    if (take("("))
        return pattern_sequence(begin, PatternTerm{PatternSyntax::tuple}, match_arm);
    if (take("<"))
        return pattern_sequence(begin, PatternTerm{PatternSyntax::pack}, match_arm);
    if (take("["))
        return pattern_sequence(begin, PatternTerm{PatternSyntax::array}, match_arm);
    if (take("struct")) {
        if (!take("{"))
            return expected("expected '{' after 'struct' in pattern");
        auto first = index;
        while ((tokens[first].text == "..." || tokens[first].text == "_") &&
               tokens[first + 1].text == ";")
            first += 2;
        if (first != index || tokens[first].text == "use")
            return pattern_bindings(begin, Kind::structure, "}");
        return pattern_sequence(begin, PatternTerm{PatternSyntax::structure}, match_arm);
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
        if (!take("...") || !take("}"))
            return expected("expected '{ ... }' scope pattern");
        return node(begin, PatternTerm{constant ? PatternSyntax::constscope : PatternSyntax::scope});
    }
    if (constant) {
        if (!take("_"))
            return expected("expected '_' in a constant value pattern");
        return node(begin, PatternTerm{PatternSyntax::literal});
    }
    if (take("let")) {
        PatternTerm region{PatternSyntax::region};
        region.writable = take("mut");
        if (take(":")) {
            auto type = pattern_atom(false);
            if (!type)
                return type.error();
            type = pattern_type_suffix(*type, false);
            if (!type)
                return type.error();
            region.parts.push_back(*type);
            if (take("=")) {
                auto initial = pattern_item(match_arm);
                if (!initial)
                    return initial.error();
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
        return pattern_sequence(begin, PatternTerm{PatternSyntax::structure, {}, *ref}, match_arm);
    }
    if (!take("("))
        return node(begin, PatternTerm{PatternSyntax::exact, {}, *ref});

    PatternTerm variant{PatternSyntax::variant, {}, *ref};
    if (token.text != ")") {
        if (match_arm && is_name(token) && token.text != "_" && tokens[index + 1].text == ")") {
            auto capture = take_name();
            use_sugar(Sugar::pattern_capture_omission, capture.span);
            const auto start = capture.span.begin;
            auto any = node(start, PatternTerm{PatternSyntax::any});
            parsent.nodes.back().span.end = start;
            PatternTerm binding{PatternSyntax::capture, {any}, {}, std::move(capture)};
            binding.legacy_capture = true;
            variant.parts.push_back(node(start, std::move(binding)));
        } else {
            auto item = parse_pattern(match_arm);
            if (!item)
                return item.error();
            variant.parts.push_back(*item);
        }
    }
    if (!take(")"))
        return expected("expected ')' after variant pattern");
    return node(begin, std::move(variant));
}

Result<ParsentRef> Parser::parse_concept(std::size_t begin, Span keyword) {
    if (!take("{"))
        return expected("expected '{' after concept");
    Concept form;
    std::vector<Span> operators{keyword};
    while (token.text != "}") {
        // A top-level arrow belongs to the requirement. Subexpressions
        // inside delimiters retain their ordinary expression grammar.
        auto saved = std::exchange(requirement_boundary, boundary());
        auto subject = expression();
        requirement_boundary = saved;
        if (!subject)
            return subject.error();
        const bool exact = take("<=>");
        if (!exact && !take("=>"))
            return expected("expected '=>' or '<=>' in a concept requirement");
        auto relation = previous();
        operators.push_back(relation);
        auto category = category_constraint();
        auto constraint = category ? Result<ParsentRef>{*category} : expression();
        if (!constraint)
            return constraint.error();
        form.requirements.push_back({*subject, *constraint, relation, exact});
        if (!take(",") && !take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after concept");
    return node(begin, std::move(form), std::move(operators));
}
} // namespace islang::parser
