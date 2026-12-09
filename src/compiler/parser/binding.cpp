#include "state.hpp"
#include <iterator>
#include <utility>

namespace islang::parser {
Result<bool> Parser::statement(Scope& body, bool braced, bool members, bool operand) {
    return statement(body, braced, members, operand, {});
}

Result<bool> Parser::statement(Scope& body, bool braced, bool members, bool operand,
                                VisibilityPrefix visibility) {
    std::vector<Statement> bindings;
    const auto first = body.statements.size();
    auto enclosing = std::exchange(expression_bindings, &bindings);
    auto result = prefixed_statement(body, braced, members, operand, visibility);
    expression_bindings = enclosing;
    if (result && !bindings.empty())
        body.statements.insert(body.statements.begin() + first,
                               std::make_move_iterator(bindings.begin()),
                               std::make_move_iterator(bindings.end()));
    return result;
}

Result<bool> Parser::prefixed_statement(Scope& body, bool braced, bool members, bool operand,
                                         VisibilityPrefix visibility) {
    if (body.member_syntax == MemberSyntax::enum_variants && (take(",") || take(";")))
        return true;
    const auto prefix_index = index;
    const auto prefix_start = token.span.begin;
    while (token.text == "pub" || (token.text == "!" && tokens[index + 1].text == "pub")) {
        const bool positive = !take("!");
        advance();
        if (body.form_exports && positive && !visibility.injected && !visibility.exported)
            visibility.injected = true;
        else
            visibility.exported = positive;
    }
    if (index != prefix_index && take("{")) {
        if (operand)
            return expected("visibility block requires a statement list");
        use_sugar(Sugar::visibility_block, {prefix_start, previous().end});
        while (token.kind != TokenKind::end && token.text != "}") {
            auto result = statement(body, true, members, false, visibility);
            if (!result)
                return result.error();
            if (!*result)
                return expected("visibility block requires statements");
        }
        if (!take("}"))
            return expected("expected '}' after visibility block");
        if (!take(";") && members)
            take(",");
        return true;
    }

    return statement_contents(body, braced, members, operand, visibility);
}

Result<bool> Parser::statement_contents(Scope& body, bool braced, bool members, bool operand,
                                         VisibilityPrefix visibility) {
    if (starts_control("intrinsic")) {
        auto implementation = parse_intrinsic();
        if (!implementation)
            return implementation.error();
        const auto first = body.statements.size();
        auto parsed = prefixed_statement(body, braced, members, operand, visibility);
        if (!parsed)
            return parsed.error();
        const auto* binding = body.statements.size() > first
            ? std::get_if<Declaration>(&body.statements[first]) : nullptr;
        if (!*parsed || !binding || body.statements.size() > first + (binding->named_callable ? 2 : 1))
            return Diag{DiagId::invalid_operation, implementation->span,
                        "intrinsic control requires a single type or fn stub declaration"};
        if (auto status = attach_intrinsic(binding->target, std::move(*implementation)); !status)
            return status.error();
        return true;
    }
    if (token.text == "#") {
        if (visibility.exported || visibility.injected)
            return expected("visibility requires a statement");
        if (starts_control("comptime_loop_limit") && !operand) {
            auto limit = parse_loop_limit();
            if (!limit)
                return limit.error();
            loop_limit = *limit;
            return true;
        }
        if (starts_control("allow") && !operand) {
            if (auto status = allow_control(); !status)
                return status.error();
            return true;
        }
        if (starts_control("isprim") || starts_control("sugar") || starts_control("legacy_pattern"))
            return expected("file control must appear in the file header");
        if (braced || operand)
            return expected("export control requires file scope");
        if (auto status = export_control(body); !status)
            return status.error();
        return true;
    }
    const auto first = body.statements.size();
    const auto start = token.span.begin;
    const bool exported = visibility.exported.value_or(false);
    const bool injected = visibility.injected;
    auto add_binding = [&](auto binding) {
        binding.injected = injected;
        body.statements.emplace_back(std::move(binding));
    };
    if (token.text == "defer") {
        const auto keyword = token.span;
        advance();
        if (exported || injected || members || operand)
            return expected("defer requires a runtime statement scope");
        const bool block = token.text == "{";
        auto value = block ? primary() : expression();
        if (!value)
            return value.error();
        if (!take(";") && !block)
            return expected("expected ';' after defer");
        body.statements.emplace_back(DoStmt{*value, false, false, keyword});
        return true;
    }
    const bool destructure_region = token.text == "let";
    const bool mutable_pattern = destructure_region && tokens[index + 1].text == "mut";
    if (token.text == "use" && is_patt_keyword(tokens[index + 1].text) &&
        tokens[index + 2].text == ":") {
        auto arrow = index + 3;
        for (; arrow < tokens.size() && tokens[arrow].kind != TokenKind::end; ++arrow) {
            if (group_closes[arrow] > arrow) {
                arrow = group_closes[arrow];
                continue;
            }
            const auto text = tokens[arrow].text;
            if (text == "=" && tokens[arrow - 1].text == ">" &&
                tokens[arrow - 1].span.end == tokens[arrow].span.begin)
                continue;
            if (text == "=>" || text == "=" || text == ";" || text == "}" || text == ")")
                break;
        }
        if (arrow < tokens.size() && tokens[arrow].text == "=>") {
            advance();
            auto pattern = operator_pattern();
            if (!pattern)
                return pattern.error();
            if (!take("=>"))
                return expected("expected '=>' after operator pattern");
            const auto implication = previous();
            auto target = [&]() -> Result<ParsentRef> {
                if ((token.text != "fn" && token.text != "form") || !is_name(tokens[index + 1]))
                    return expression();
                Scope definitions;
                auto parsed = statement_contents(definitions, braced, members, true, {});
                if (!parsed)
                    return parsed.error();
                auto label = *std::get<Declaration>(definitions.statements.front()).label;
                for (auto& definition : definitions.statements)
                    body.statements.push_back(std::move(definition));
                return node(label.span.begin, std::move(label));
            }();
            if (!target)
                return target.error();
            auto registration = Declaration{{}, *target, exported, false, implication};
            registration.operator_pattern = *pattern;
            add_binding(std::move(registration));
            if (auto status = finish_binding(body, first, start, exported || injected, operand); !status)
                return status.error();
            return true;
        }
    }
    if ((token.text == "use" || destructure_region) &&
        is_patt_keyword(tokens[index + (mutable_pattern ? 2 : 1)].text)) {
        if (members)
            return expected("destructuring requires a scope");
        advance();
        if (mutable_pattern)
            advance();
        const auto keyword = token.span;
        advance(); // pattern
        auto pattern = parse_patt();
        if (!pattern)
            return pattern.error();
        if (!take("="))
            return expected("expected '=' after a destructuring pattern");
        const auto equal = previous();
        auto subject = expression();
        if (!subject)
            return subject.error();
        auto application = node(keyword.begin, PattApplication{*pattern, *subject}, {keyword, equal});
        if (destructure_region)
            application = node(start, Let{mutable_pattern, {}, application});
        add_binding(Import{application, exported});
        if (auto status = finish_binding(body, first, start, exported || injected, operand); !status)
            return status.error();
        return true;
    }
    if (token.text == "fn" && is_name(tokens[index + 1])) {
        use_sugar(Sugar::named_entity, token.span);
        const auto begin = token.span.begin;
        advance();
        auto label = binding_name();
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
        auto binding = Declaration{*label, value, exported, false, {}, constraint};
        binding.named_callable = syntax.body.has_value();
        const auto operation = syntax.operator_pattern;
        add_binding(std::move(binding));
        if (operation && syntax.body) {
            if (parameters)
                return expected("operator pattern in a generic fn requires a separate 'use patt:' registration");
            auto target = node(label->span.begin, *label);
            auto registration = Declaration{{}, target, exported};
            registration.operator_pattern = operation;
            add_binding(std::move(registration));
        }
        if (take("in")) {
            auto status = single_statement_scope(body, first, start, exported || injected, operand);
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
        auto label = binding_name();
        if (!label)
            return label.error();
        advance();
        const auto equal = previous();
        auto target = parse_const(begin);
        if (!target)
            return target.error();
        auto constraint = binding_kind("literal", label->span.end);
        add_binding(Declaration{std::move(label).value(), *target, exported, false, equal, constraint});
        if (take("in")) {
            auto status = single_statement_scope(body, first, start, exported || injected, operand);
            if (!status)
                return status.error();
        } else if (!operand) {
            if (auto status = terminate_statement("const binding"); !status)
                return status.error();
        }
        return true;
    }
    if (take("use")) {
        if (token.kind == TokenKind::word && !is_name(token) &&
            token.text != "let" && tokens[index + 1].text == "=")
            return expected("expected identifier");
        const auto binding_head = [&](std::size_t i) {
            return i + 1 < tokens.size() && is_name(tokens[i]) && (tokens[i + 1].text == "=" ||
                tokens[i + 1].text == ":" || tokens[i + 1].text == "=>");
        };
        const auto grouped = token.text == "{" && (computed_binding(index + 1) || binding_head(index + 1));
        if (!grouped && !computed_binding(index) && !binding_head(index)) {
            auto target = expression();
            if (!target)
                return target.error();
            const bool postposed = take("as");
            std::optional<Name> label;
            const auto* bare = std::get_if<Name>(&parsent[*target].as);
            if (!postposed && bare && !bare->builtin) {
                add_binding(Import{*target, exported, bare->text == "_"
                    ? std::nullopt : std::optional{*bare}});
                if (auto status = finish_binding(body, first, start, exported || injected, operand); !status)
                    return status.error();
                return true;
            }
            if (!postposed) {
                auto inferred = referenced_name(*target);
                if (!inferred)
                    return inferred.error();
                label = std::move(inferred).value();
            }
            if (postposed) {
                use_sugar(Sugar::postposed_binding, previous());
                auto alias = binding_name();
                if (!alias)
                    return alias.error();
                label = std::move(*alias);
            }
            if (label) {
                if (label->text == "_")
                    return Diag{DiagId::expected_name, label->span, "'_' cannot be bound explicitly"};
                if (!postposed)
                    use_sugar(Sugar::inferred_binding_name, label->span);
                add_binding(Declaration{std::move(label), *target, exported,
                    false, {}, postposed ? std::nullopt : std::optional{BindingConstraint{}}});
            } else {
                add_binding(Import{*target, exported});
            }
            if (auto status = finish_binding(body, first, start, exported || injected, operand); !status)
                return status.error();
            return true;
        }
        if (auto status = declaration_list(body, false, false, exported, false, start, operand, injected); !status)
            return status.error();
        return true;
    }
    if (token.text == "form" && is_name(tokens[index + (tokens[index + 1].text == "!" ? 2 : 1)])) {
        use_sugar(Sugar::named_entity, token.span);
        auto begin = token.span.begin;
        advance();
        const auto expansion_marker = take("!") ? std::optional{previous()} : std::nullopt;
        auto label = binding_name();
        if (!label)
            return label.error();
        bool block_body = false;
        auto form = parse_form(begin, &block_body, expansion_marker);
        if (!form)
            return form.error();
        const auto constraint = binding_kind("form", begin);
        auto binding = Declaration{std::move(*label), *form, exported, false, {}, constraint};
        binding.named_callable = true;
        add_binding(std::move(binding));
        if (take("in")) {
            auto status = single_statement_scope(body, first, start, exported || injected, operand);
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
         constructor == "space" || constructor == "concept" || (constructor == "type" &&
             (tokens[index + 2].text == "=" ||
              (tokens[index + 2].text == "<" && angle_closes[index + 2] &&
               tokens[*angle_closes[index + 2] + 1].text == "="))))) {
        use_sugar(Sugar::named_entity, token.span);
        const auto keyword = token;
        auto begin = token.span.begin;
        advance();
        auto label = binding_name();
        if (!label)
            return label.error();
        std::optional<FormGroups> parameters;
        if (token.text == "<") {
            auto parsed = form_parameters(true);
            if (!parsed)
                return parsed.error();
            parameters = std::move(parsed).value();
        }
        if (constructor == "type" && !take("="))
            return expected("expected '=' in named type declaration");
        auto value = parse_constructor(keyword);
        if (!value)
            return value.error();
        auto target = *value;
        if (parameters)
            target = nest_form(begin, std::move(*parameters),
                               kind_term(std::string(constructor), label->span.end), target);
        const auto constraint = binding_kind(parameters ? "form" : std::string(constructor), begin);
        add_binding(Declaration{std::move(*label), target, exported, false, {}, constraint});
        if (take("in")) {
            auto status = single_statement_scope(body, first, start, exported || injected, operand);
            if (!status)
                return status.error();
        } else if (!operand && !take(";") && constructor == "type" &&
                   token.kind != TokenKind::end && token.text != "}") {
            return expected("expected ';' after type declaration");
        }
        return true;
    }
    if (token.text == "let") {
        const bool region_exported =
            visibility.exported.value_or(body.member_syntax == MemberSyntax::union_fields);
        const auto start_of_region = index + (tokens[index + 1].text == "mut" ? 2 : 1);
        const auto& next = tokens[start_of_region];
        const bool computed = computed_binding(start_of_region);
        if (!computed && next.kind != TokenKind::end && next.text != ":" && next.text != "=" &&
            next.text != "{" &&
            !(next.kind == TokenKind::word &&
              (tokens[start_of_region + 1].text == ":" || tokens[start_of_region + 1].text == "=")))
            return postposed_region(body, first, start, operand, region_exported, injected);
        if (computed || next.kind == TokenKind::word || next.text == "{") {
            use_sugar(Sugar::named_region, token.span);
            advance();
            if (auto status = declaration_list(body, true, false, region_exported, false, start, operand, injected); !status)
                return status.error();
            return true;
        }
    }
    if (take("static")) {
        if (take("let"))
            use_sugar(Sugar::named_region, previous());
        if (auto status = declaration_list(body, true, members, exported, true, {}, operand, injected); !status)
            return status.error();
        return true;
    }
    if (body.member_syntax == MemberSyntax::enum_variants && is_name(token) &&
        (tokens[index + 1].text == "(" || tokens[index + 1].text == "," ||
         tokens[index + 1].text == ";" || tokens[index + 1].text == "}"))
        return enum_variant(body, visibility.exported.value_or(true));
    const bool field_exported = visibility.exported.value_or(body.member_syntax == MemberSyntax::union_fields);
    if (members && is_name(token) && tokens[index + 1].text == "!" &&
        tokens[index + 2].text == ":") {
        auto label = take_name();
        use_sugar(Sugar::member_expansion, token.span);
        advance();
        advance();
        auto type = type_operand();
        if (!type)
            return type.error();
        auto region = node(label.span.begin, Let{true, *type, {}});
        add_binding(Declaration{label, region, field_exported, false, {},
            binding_kind("region", start), true});
        if (!take(",") && token.text != "}")
            if (auto status = terminate_statement("field declaration"); !status)
                return status.error();
        return true;
    }
    if (members && token.kind == TokenKind::word &&
        (tokens[index + 1].text == ":" || tokens[index + 1].text == "=") &&
        token.text != "let")
    {
        use_sugar(Sugar::field_declaration, token.span);
        if (auto status = declaration_list(body, true, true, field_exported); !status)
            return status.error();
        return true;
    }
    if (visibility.exported || injected) {
        if (visibility.exported || operand)
            return expected("visibility requires a binding or named constructor");
        auto value = expression(1, true, false);
        if (!value)
            return value.error();
        const auto op = statement_operator();
        if (assignment(op.text)) {
            auto item = parse_assignment(*value, op);
            if (!item)
                return item.error();
            value = node(parsent[*value].span.begin, std::move(item).value(), {op.span});
        }
        if (!take(";"))
            return expected("expected ';' after injected statement");
        body.statements.emplace_back(DoStmt{*value, false, true});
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
            if (operand || token.kind == TokenKind::end || (braced && token.text == "}")) {
                body.tail = node(parsent[*lhs].span.begin, std::move(*item), {op.span});
                return false;
            }
            body.statements.emplace_back(std::move(item).value());
        } else if (operand) {
            body.tail = *lhs;
            return false;
        } else if (token.text == ";") {
            if (std::holds_alternative<Let>(parsent[*lhs].as))
                add_binding(Declaration{std::nullopt, *lhs});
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

Result<ParsentRef> Parser::postposed_operand(Scope& parsed) {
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

Result<ParsentRef> Parser::region_form(std::size_t begin) {
    bool mut = take("mut");
    return region_after_name(begin, mut);
}

Result<ParsentRef> Parser::region_after_name(std::size_t begin, bool mut, Scope* enclosing) {
    std::vector<Span> operators;
    const auto bare = !enclosing && token.text == "=" ? std::optional{token.span} : std::nullopt;
    if (token.text != "=") {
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
            auto label = binding_name();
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
            auto type = type_operand();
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
        if (bare) {
            auto ref = *initial;
            while (const auto* group = std::get_if<Group>(&parsent[ref].as)) {
                if (!group->inner)
                    break;
                ref = *group->inner;
            }
            const auto& value = parsent[ref].as;
            if (!std::holds_alternative<Space>(value) && !std::holds_alternative<PattApplication>(value))
                use_sugar(Sugar::bare_let, *bare);
        }
    }
    return node(begin, let, std::move(operators));
}

Status Parser::single_statement_scope(Scope& body, std::size_t first, std::size_t begin,
                              bool exported, bool operand, bool demand_regions) {
    auto keyword = previous();
    use_sugar(Sugar::scoped_binding, keyword);
    if (exported)
        return Diag{DiagId::expected_token, keyword, "scoped binding cannot be exported"};
    if (token.kind == TokenKind::end || token.text == "}")
        return expected("expected a statement after 'in'");

    Scope local;
    local.introduces_done = false;
    local.demand_regions = demand_regions;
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
        local.comptime_bindings = std::holds_alternative<ConstExpr>(value) ||
                                     std::holds_alternative<ConstScope>(value) ||
                                     (nested && nested->comptime_bindings);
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

ParsentRef Parser::kind_term(std::string spelling, std::size_t position) {
    const auto ref = ParsentRef{parsent.nodes.size()};
    const auto span = Span{position, position};
    parsent.nodes.push_back({span, Name{std::move(spelling), span}});
    return ref;
}

BindingConstraint Parser::binding_kind(std::string spelling, std::size_t position) {
    return {kind_term(std::move(spelling), position)};
}

Result<BindingConstraint> Parser::binding_constraint() {
    if (token.text == "=" || (token.text == "_" && tokens[index + 1].text == "=")) {
        if (!take("_"))
            use_sugar(Sugar::use_constraint_omission, token.span);
        return BindingConstraint{};
    }
    auto term = constraint_operand();
    if (!term)
        return term.error();
    return BindingConstraint{*term};
}

bool Parser::computed_binding(std::size_t start) const {
    if (start + 1 >= tokens.size() || tokens[start].text == "let" ||
        (is_name(tokens[start]) && (tokens[start + 1].text == "=" || tokens[start + 1].text == ":")))
        return false;
    const auto depth = group_depths[start];
    for (auto at = start; tokens[at].kind != TokenKind::end; ++at) {
        const auto text = tokens[at].text;
        if (group_depths[at] < depth)
            break;
        if (group_depths[at] != depth)
            continue;
        if (angle_closes[at]) {
            at = *angle_closes[at];
            continue;
        }
        if (text == "!" && (tokens[at + 1].text == "=" || tokens[at + 1].text == ":"))
            return true;
        if (text == "=" && at > start)
            return true;
        if (text == ":" && at > start &&
            (tokens[at + 1].text == "=" ||
             (tokens[at + 1].text == "_" && tokens[at + 2].text == "=")))
            return true;
        if (text == ":" || text == ";" || text == "," ||
            text == "}" || text == ")" || text == "in" || text == "as")
            break;
    }
    return false;
}

Status Parser::declaration_list(Scope& body, bool regions, bool implicit_fields, bool exported,
                        bool is_static, std::optional<std::size_t> binding_begin,
                        bool operand, bool injected) {
    auto first = body.statements.size();
    bool grouped = !implicit_fields && take("{");
    if (grouped)
        use_sugar(Sugar::binding_list, previous());
    do {
        auto begin = token.span.begin;
        bool mut   = regions && take("mut");
        std::optional<Name> label;
        std::optional<ParsentRef> computed;
        if (computed_binding(index)) {
            auto expression = postfix(false);
            if (!expression)
                return expression.error();
            const auto* solve = std::get_if<Solve>(&parsent[*expression].as);
            computed = solve ? solve->operand : *expression;
        } else {
            const bool can_omit = regions && !implicit_fields && !is_static;
            auto identifier = can_omit ? name() : binding_name();
            if (!identifier)
                return identifier.error();
            if (identifier->text != "_")
                label = std::move(*identifier);
            else if (exported && body.member_syntax != MemberSyntax::union_fields)
                return Diag{DiagId::expected_name, identifier->span, "public region requires a name"};
        }
        std::optional<BindingConstraint> constraint;
        bool overload = false;
        if (regions) {
            constraint = binding_kind("region", begin);
        } else {
            if (take(":")) {
                auto result = binding_constraint();
                if (!result)
                    return result.error();
                constraint = *result;
            }
            if (!constraint && take("=>"))
                overload = true;
            else if (!take("="))
                return expected("expected '='");
        }
        auto binding_operator = regions ? std::nullopt : std::optional{previous()};
        auto value = regions ? region_after_name(begin, mut, &body) : expression();
        if (!value)
            return value.error();
        const bool public_binding = (label || computed) && exported;
        body.statements.emplace_back(
            Declaration{std::move(label), *value, public_binding, is_static, binding_operator, constraint,
                        false, computed, regions && binding_begin && !allow_unowned_region
                            ? std::optional{Span{*binding_begin, *binding_begin + 3}} : std::nullopt,
                        injected, overload});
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
                                      exported || injected, operand, regions);
    if (operand)
        return std::monostate{};
    if (grouped) {
        take(";");
    } else if (!(implicit_fields && token.text == "}")) {
        return terminate_statement(implicit_fields ? "field declaration" :
                                   regions ? "region declaration" : "use binding");
    }
    return std::monostate{};
}

Status Parser::finish_binding(Scope& body, std::size_t first, std::size_t start, bool exported,
                      bool operand, bool demand_regions) {
    if (take("in"))
        return single_statement_scope(body, first, start, exported, operand, demand_regions);
    if (!operand)
        return terminate_statement("binding");
    return std::monostate{};
}

Result<bool> Parser::postposed_region(Scope& body, std::size_t first, std::size_t start, bool operand,
                                      bool exported, bool injected) {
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
    if (label->text == "_" && exported && body.member_syntax != MemberSyntax::union_fields)
        return Diag{DiagId::expected_name, label->span, "public region requires a name"};
    Let region{mut, {}, *initial};
    if (take(":") && !take("_")) {
        auto type = type_operand();
        if (!type)
            return type.error();
        region.type = *type;
    }
    const auto target = node(start, std::move(region));
    const auto constraint = binding_kind("region", start);
    const bool named = label->text != "_";
    body.statements.emplace_back(Declaration{named ? std::optional{std::move(*label)} : std::nullopt,
        target, named && exported, false, {}, constraint, false, {}, allow_unowned_region
            ? std::nullopt : std::optional{Span{start, start + 3}}, injected});
    if (auto status = finish_binding(body, first, start, exported || injected, operand, true); !status)
        return status.error();
    return true;
}
} // namespace islang::parser
