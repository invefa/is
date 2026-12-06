#include "elaborator.hpp"
#include "compiler/parser/parser.hpp"
#include <algorithm>

namespace islang {
namespace {
using parser::Fragment;

Fragment fragment_kind(CompentRef pattern, const Compctx& ctx) {
    const auto& term = std::get<Patt>(ctx[pattern]);
    if (term.shapes == scope_shape(false))
        return Fragment::scope;
    if (term.op == PattOp::constraint && term.operand) {
        if (auto kind = constraint_kind(*term.operand, ctx)) {
            if (*kind == Kind::name)
                return Fragment::name;
            if (*kind == Kind::scope)
                return Fragment::scope;
        }
    }
    if ((term.op == PattOp::capture || term.op == PattOp::constraint) && !term.parts.empty())
        return fragment_kind(term.parts.front(), ctx);
    return Fragment::expression;
}

Span extent(std::span<const parser::Lexeme> input, Span fallback) {
    return input.empty() ? fallback : Span{input.front().span.begin, input.back().span.end};
}

bool placeholder(const parser::Parsent& syntax, parser::ParsentRef ref) {
    const auto* name = std::get_if<parser::Name>(&syntax[ref].as);
    return name && !name->builtin && name->text == "_";
}
} // namespace

Result<CompentRef> Elaborator::elaborate_lexical_pattern(const parser::LexicalPattern& syntax,
    const semantic::LexicalScope& env) {
    auto matcher = std::make_shared<LexicalMatcher>();
    PattNames names;
    for (const auto& entry : syntax.items) {
        std::optional<CompentRef> part;
        if (entry.pattern) {
            auto result = elaborate_patt(*entry.pattern, env, {}, names, PattDomain::entity);
            if (!result)
                return result.error();
            if (auto status = validate_patt(*result, parsent[*entry.pattern].span); !status)
                return status.error();
            part = *result;
        }
        auto quoted = entry.token;
        if (part) {
            const auto& pattern = std::get<Patt>(ctx[*part]);
            if (pattern.op == PattOp::exact && pattern.operand)
                if (const auto* token = std::get_if<LexicalToken>(&ctx[*pattern.operand])) {
                    quoted = token->token;
                    part.reset();
                }
        }
        matcher->items.push_back({std::move(quoted), part,
            entry.highlight ? std::optional{entry.highlight->kind} : std::nullopt});
    }
    return ctx.add(Patt{.op = PattOp::lexical, .lexical = std::move(matcher)});
}

Result<CompentRef> Elaborator::apply_lexical(const LexicalMatcher& matcher, EntRef argument,
                                             const semantic::LexicalScope& env) {
    std::optional<parser::Lexeme> single;
    std::shared_ptr<const std::vector<parser::Lexeme>> sequence;
    std::span<const parser::Lexeme> input;
    auto input_span = argument.span;
    if (const auto* token = std::get_if<LexicalToken>(&ctx[argument.id])) {
        single = token->token;
        input = std::span{&*single, 1};
    } else if (const auto* tokens = std::get_if<LexicalTokens>(&ctx[argument.id])) {
        sequence = tokens->tokens;
        input = *sequence;
        input_span = tokens->source;
    } else {
        return Diag{DiagId::invalid_operation, argument.span, "lexical pattern requires a token or tokens input"};
    }
    std::size_t consumed{};
    auto matched = match_lexical(matcher, input, env, input_span, consumed);
    if (!matched)
        return matched.error();
    if (consumed != input.size())
        return Diag{DiagId::invalid_operation, input[consumed].span, "unexpected token after lexical pattern"};
    return matched;
}

Result<CompentRef> Elaborator::match_lexical(const LexicalMatcher& matcher,
    std::span<const parser::Lexeme> input, const semantic::LexicalScope& env, Span span,
    std::size_t& consumed) {
    Space captured;
    std::vector<PattCapture> captures;
    std::vector<parser::ParsentRef> syntax_fragments;
    consumed = 0;
    for (std::size_t i = 0; i < matcher.items.size(); ++i) {
        const auto& entry = matcher.items[i];
        const auto at = consumed < input.size() ? input[consumed].span : Span{span.end, span.end};
        if (entry.token) {
            if (consumed == input.size() || input[consumed].spelling != entry.token->spelling)
                return Diag{DiagId::expected_token, at,
                            "expected lexical token '" + entry.token->spelling + "'"};
            if (trace && entry.highlight) {
                // An escaped input token's span also contains its leading dollar.
                const auto begin = at.end - input[consumed].spelling.size();
                auto [style, inserted] = trace->contextual_highlights.try_emplace(
                    std::pair{begin, at.end}, entry.highlight);
                if (!inserted && style->second != entry.highlight)
                    style->second.reset();
            }
            ++consumed;
            continue;
        }
        if (consumed == input.size())
            return Diag{DiagId::expected_token, at, "expected a lexical pattern fragment"};
        const auto kind = fragment_kind(*entry.pattern, ctx);
        auto rest = input.subspan(consumed);
        const auto* next = i + 1 < matcher.items.size() ? &matcher.items[i + 1] : nullptr;
        auto limit = rest.size();
        if (kind == Fragment::name) {
            limit = 1;
        } else if (kind == Fragment::expression && next) {
            const bool scope_follows = next->pattern &&
                fragment_kind(*next->pattern, ctx) == Fragment::scope;
            std::size_t depth = 0;
            for (std::size_t j = 0; j < rest.size(); ++j) {
                const auto& text = rest[j].spelling;
                const bool lexical_open = j > 0 && rest[j - 1].spelling == "$" && text == "{";
                if (!depth && ((next->token && text == next->token->spelling) ||
                              (scope_follows && text == "{" && !lexical_open))) {
                    limit = j;
                    break;
                }
                if (text == "(" || text == "[" || text == "{")
                    ++depth;
                else if (depth && (text == ")" || text == "]" || text == "}"))
                    --depth;
            }
        }
        if (!limit)
            return Diag{DiagId::expected_token, at, "expected a fragment before the next lexical item"};
        std::size_t used{};
        auto parsed = parse_fragment(rest.first(limit), *fragments, used, kind, limit < rest.size());
        if (!parsed)
            return parsed.error();
        if (limit < rest.size() && used != limit)
            return Diag{DiagId::expected_token, rest[used].span, "unexpected token in lexical fragment"};
        syntax_fragments.push_back(*parsed);
        const auto range = extent(rest.first(used), at);
        consumed += used;
        Result<CompentRef> subject = [&]() -> Result<CompentRef> {
            if (kind == Fragment::name) {
                const auto& name = std::get<parser::Name>(parsent[*parsed].as);
                if (name.text == "_")
                    return Diag{DiagId::expected_name, range, "expected a nonempty capture name"};
                return ctx.add(Name{name.text, {}, name.span});
            }
            if (kind == Fragment::scope)
                return ctx.add(Scope{{}, CapturedScope{*parsed, env.capture(), env.capture_form_call()}});
            return elaborate_compent(*parsed, env);
        }();
        if (!subject)
            return subject.error();
        auto match = match_patt(*entry.pattern, {*subject, range}, false, {}, captures);
        if (!match)
            return match.error();
        if (!match->possible)
            return Diag{DiagId::invalid_operation, range, "fragment does not match lexical pattern"};
        for (const auto& capture : match->captures) {
            if (std::ranges::any_of(captures, [&](const auto& previous) {
                    return previous.name.text == capture.name.text;
                }))
                return Diag{DiagId::duplicate_binding, range,
                            "duplicate lexical capture '" + capture.name.text + "'"};
            captures.push_back(capture);
            if (capture.exported)
                captured.exports.emplace_back(capture.name.text, capture.output().id, capture.name.span);
            else
                record(capture.name.span, capture.value.id, OccurrenceRole::binding);
        }
    }
    if (trace) {
        trace->lexical_fragments.insert_or_assign({span.begin, span.end}, std::move(syntax_fragments));
        for (const auto& capture : captured.exports)
            record(*capture.declaration, capture.target, OccurrenceRole::member);
    }
    return ctx.add(std::move(captured));
}

Result<CompentRef> Elaborator::redirect_scope(const parser::RedirectScope& redirect,
    const semantic::LexicalScope& env, Span span) {
    auto operand = resolve_compent(redirect.operand, env);
    if (!operand)
        return operand.error();
    const auto* scope = std::get_if<Scope>(&ctx[operand->id]);
    if (!scope || !scope->captured)
        return Diag{DiagId::invalid_operation, span, "'@_' requires a captured scope"};
    const auto parsed = scope->captured->definition;
    semantic::LexicalScope lexical{&env, scope->captured->captures};
    lexical.name_boundary = true;
    semantic::LexicalScope caller;
    if (scope->captured->form_caller) {
        caller.bindings = *scope->captured->form_caller;
        lexical.form_caller = &caller;
    }
    Bindings exposed;
    for (auto current = &env; current; current = current->parent) {
        for (const auto& binding : current->bindings)
            if (binding.generated_name && !find_binding(exposed, binding.name))
                exposed.push_back(binding);
        if (current->name_boundary)
            break;
    }
    const auto range = parsent[parsed].span;
    if (trace && !exposed.empty()) {
        SemanticTrace::RedirectedBindings bindings{range, {}};
        for (const auto& binding : exposed)
            bindings.names.emplace_back(binding.name, binding.target);
        trace->redirected_bindings.push_back(std::move(bindings));
    }
    semantic::LexicalScope visible{&lexical, std::move(exposed)};
    semantic::LexicalScope local{&visible};
    auto block = std::get<parser::Scope>(parsent[parsed].as);
    block.introduces_done = false;
    block.label.reset();
    redirected_scopes.push_back(range);
    auto result = elaborate_scope(block, local, range, nullptr);
    if (result)
        record(range, *result, OccurrenceRole::expression);
    redirected_scopes.pop_back();
    return result;
}

Result<CompentRef> Elaborator::external_application(const parser::ExternalApplication& application,
    const semantic::LexicalScope& env, Span span, bool* constructed_region) {
    auto callee = application.callee;
    std::vector<parser::ParsentRef> reserved;
    const auto extract = [&](const auto* call) {
        if (call && std::ranges::any_of(call->arguments,
            [&](auto argument) { return placeholder(parsent, argument); })) {
            callee = call->callee;
            reserved = call->arguments;
        }
    };
    extract(std::get_if<parser::Call>(&parsent[callee].as));
    extract(std::get_if<parser::FormApplication>(&parsent[callee].as));
    auto target = resolve_compent(callee, env);
    if (!target)
        return target.error();
    const auto* form = std::get_if<Form>(&ctx[target->id]);
    const auto* fn = std::get_if<Fn>(&ctx[target->id]);
    const auto* signature = fn ? type_if<FnType>(&ctx[fn->signature]) : nullptr;
    const auto external = form ? form->external : fn ? fn->external : std::vector<std::size_t>{};
    if (external.empty())
        return Diag{DiagId::invalid_operation, span, "call target has no external parameters"};
    const auto parameters = form ? form->parameters : signature->parameters;
    const auto repeated = form ? form->repeated : signature->repeated;
    if ((!reserved.empty() && reserved.size() != parameters.size()) ||
        (reserved.empty() && external.size() != parameters.size()))
        return Diag{DiagId::invalid_operation, span,
                    "external application requires a seat for each parameter"};

    // A final lexical argument can use the tail of an application without delimiters.
    // Interior lexical arguments use the same explicit token boundary as ordinary application.
    const auto* last_pattern = std::get_if<Patt>(&ctx[parameters[external.back()]]);
    const bool raw_tail = !repeated && last_pattern && last_pattern->lexical;

    const std::span<const parser::Lexeme> input = application.input;
    std::vector<parser::ParsentRef> parsed;
    std::size_t cursor = 0;
    const auto fixed_prefix = raw_tail ? external.size() - 1 : input.size();
    for (std::size_t i = 0; cursor < input.size() && i < fixed_prefix; ++i) {
        std::size_t used{};
        auto operand = parse_fragment(input.subspan(cursor), *fragments, used);
        if (!operand)
            return operand.error();
        parsed.push_back(*operand);
        cursor += used;
    }
    if (raw_tail) {
        if (cursor == input.size())
            return Diag{DiagId::expected_token, span, "expected a lexical argument"};
        const auto tokens = input.subspan(cursor);
        if (tokens.size() > 1 && tokens[0].spelling == "$" && tokens[1].spelling == "{") {
            std::size_t used{};
            auto operand = parse_fragment(tokens, *fragments, used);
            if (!operand)
                return operand.error();
            parsed.push_back(*operand);
            cursor += used;
        } else {
            auto ref = parser::ParsentRef{fragments->nodes.size()};
            fragments->nodes.push_back({extent(tokens, span), parser::LexicalInput{{tokens.begin(), tokens.end()}}});
            parsed.push_back(ref);
            cursor = input.size();
        }
    }
    const bool external_repeat = repeated && std::ranges::binary_search(external, *repeated);
    const auto fixed = external.size() - (external_repeat ? 1 : 0);
    if (cursor != input.size() || parsed.size() < fixed || (!external_repeat && parsed.size() != fixed))
        return Diag{DiagId::invalid_operation, span, "wrong external argument count"};

    std::vector<parser::ParsentRef> arguments;
    cursor = 0;
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        const bool is_external = std::ranges::binary_search(external, i);
        if (!reserved.empty() && placeholder(parsent, reserved[i]) != is_external)
            return Diag{DiagId::invalid_operation, parsent[reserved[i]].span,
                        "'_' must occupy an external parameter seat"};
        if (!is_external) {
            arguments.push_back(reserved[i]);
            continue;
        }
        const auto count = repeated == i ? parsed.size() - fixed : 1;
        for (std::size_t n = 0; n < count; ++n)
            arguments.push_back(parsed[cursor++]);
    }
    if (trace) {
        auto [site, inserted] = trace->external_calls.try_emplace(
            std::pair{span.begin, span.end}, SemanticTrace::ExternalCall{callee, arguments, form != nullptr});
        if (!inserted && site->second) {
            const auto same_syntax = [&](auto first, auto second) {
                const auto& left = parsent[first];
                const auto& right = parsent[second];
                return left.span.begin == right.span.begin && left.span.end == right.span.end &&
                    left.as.index() == right.as.index();
            };
            const auto& recorded = *site->second;
            if (recorded.form != (form != nullptr) || !same_syntax(recorded.callee, callee) ||
                !std::ranges::equal(recorded.arguments, arguments, same_syntax))
                site->second.reset();
        }
    }
    if (form)
        return apply_form({callee, std::move(arguments)}, env, span, constructed_region, target->id);
    return call_fn({callee, std::move(arguments)}, env, span, target->id);
}
} // namespace islang
