#include "elaborator.hpp"
#include "compiler/parser/parser.hpp"
#include "kinds_source.hpp"
#include <algorithm>
#include "compiler/source/sources.hpp"

namespace islang {
Result<EntRef> Elaborator::resolve_compent(parser::ParsentRef ref, const semantic::LexicalScope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    const auto span = parsent[ref].span;
    if (inferring_fns.contains(*id))
        return Diag{DiagId::invalid_operation, span, "recursive fn requires an explicit result type"};
    auto pending = pending_fns.find(*id);
    if (pending != pending_fns.end() && pending->second.infer_result) {
        if (auto status = complete_fn(*id); !status)
            return status.error();
    }
    return EntRef{*id, span};
}

Diag Elaborator::type_mismatch(Span span, std::string message, CompentRef expected,
                               CompentRef actual, DiagId code) const {
    message += ": expected " + ctx.describe_type(expected) + ", found " + ctx.describe_type(actual);
    return {code, span, std::move(message)};
}

bool Elaborator::is_form_instantiation(Span range) const {
    if (std::ranges::any_of(redirected_scopes, [&](Span body) {
        return body.begin <= range.begin && range.end <= body.end;
    }))
        return false;
    return std::ranges::any_of(form_definitions, [&](Span definition) {
        return definition.begin <= range.begin && range.end <= definition.end;
    });
}

void Elaborator::record(Span range, CompentRef compent, OccurrenceRole role,
                         std::optional<Span> declaration, bool colorable) const {
    if (trace)
        trace->occurrences.push_back({range, compent, role, declaration, is_form_instantiation(range), colorable});
}

Result<CompentRef> Elaborator::elaborate_compent(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                                Access access, bool* constructed_region) {
    auto result = elaborate_node(ref, env, access, constructed_region);
    if (trace && result) {
        const auto& node = parsent[ref];
        if (std::holds_alternative<parser::Name>(node.as))
            return result;
        if (const auto* let = std::get_if<parser::Let>(&node.as); let && !let->type)
            if (const auto* region = ctx.region_of(*result))
                record_type_path(node.span, region->type, env);
        if (std::holds_alternative<parser::Struct>(node.as) ||
                   std::holds_alternative<parser::Union>(node.as) ||
                   std::holds_alternative<parser::Enum>(node.as) ||
                   std::holds_alternative<parser::Tuple>(node.as) ||
                   ((std::holds_alternative<parser::Subscript>(node.as) ||
                     std::holds_alternative<parser::Slice>(node.as) ||
                     std::holds_alternative<parser::Pointer>(node.as)) && ctx.is_type(*result)) ||
                   std::holds_alternative<parser::Type>(node.as) ||
                   std::holds_alternative<parser::Space>(node.as) ||
                   std::holds_alternative<parser::Scope>(node.as) ||
                   std::holds_alternative<parser::Let>(node.as) ||
                   std::holds_alternative<parser::Form>(node.as)) {
            record(node.span, *result, OccurrenceRole::definition);
        } else
            record(node.span, *result, OccurrenceRole::expression);
    }
    return result;
}

Result<CompentRef> Elaborator::elaborate_node(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                             Access access, bool* constructed_region) {
    const auto& node = parsent[ref];
    if (auto literal = std::get_if<parser::Literal>(&node.as))
        return elaborate_literal(*literal, node.span);
    if (auto literal = std::get_if<parser::StringLiteral>(&node.as))
        return elaborate_string(*literal, node.span);
    if (auto literal = std::get_if<parser::CharacterLiteral>(&node.as))
        return elaborate_character(*literal, node.span);
    if (auto keyword = std::get_if<parser::KindKeyword>(&node.as))
        return builtin_kind(ctx, builtins, keyword->kind);
    if (auto name = std::get_if<parser::Name>(&node.as)) {
        auto target = (name->builtin ? builtins : env).resolve(name->text);
        if (!target && !name->builtin)
            target = env.resolve_at_form_call(name->text);
        if (!target) {
            if (auto* probe = env.reference_probe(); probe && probe->allow_missing_name)
                probe->unavailable = semantic::UnavailableReference{name->span};
            return Diag{DiagId::unknown_name, name->span, "unknown name '" + name->text + "'"};
        }
        const bool direct = access == Access::direct || access == Access::binding_name;
        auto id = direct ? target->target : target->retained_name.value_or(target->target);
        // Constructor shorthand inserts a zero-width subject. It participates
        // in lookup, but there is no source name to report at that location.
        const auto role = name->text == "_" && node.span.begin == node.span.end
            ? std::nullopt : std::optional{OccurrenceRole::reference};
        return interpret(id, node.span, access, name->builtin ? nullptr : &env,
                         role, target->declaration);
    }
    if (auto path = std::get_if<parser::Path>(&node.as)) {
        const bool direct = access == Access::direct || access == Access::binding_name;
        auto target = elaborate_path(*path, env, {}, direct);
        if (!target)
            return target.error();
        return interpret(*target, node.span, access, &env);
    }
    if (auto selection = std::get_if<parser::SpaceSelection>(&node.as))
        return select_space(*selection, env);
    if (auto init = std::get_if<parser::BracedInit>(&node.as))
        return elaborate_braced_init(*init, env);
    if (auto dot = std::get_if<parser::Dot>(&node.as))
        return elaborate_dot(ref, *dot, env);
    if (auto retain = std::get_if<parser::Retain>(&node.as)) {
        auto inner = retain->operand;
        while (auto group = std::get_if<parser::Group>(&parsent[inner].as)) {
            if (!group->inner)
                break;
            inner = *group->inner;
        }
        const auto* caller = env.form_call();
        const auto* nested = std::get_if<parser::Retain>(&parsent[inner].as);
        const bool keep_at_call = caller && !retain->resolve && nested && !nested->resolve &&
            std::holds_alternative<parser::Name>(parsent[nested->operand].as);
        if (keep_at_call)
            inner = nested->operand;
        auto name = std::get_if<parser::Name>(&parsent[inner].as);
        if (!retain->resolve && name) {
            const auto& spelling = name->text;
            if (spelling == "_")
                return ctx.intern_name("", {});
            const auto& names = name->builtin ? builtins : caller ? *caller : env;
            auto binding = names.resolve(spelling);
            if (!binding && caller && !name->builtin)
                binding = names.resolve_at_form_call(spelling);
            const bool resolve_at_call = caller && !keep_at_call && access != Access::raw &&
                access != Access::binding_name && !name->builtin;
            if (resolve_at_call) {
                if (!binding)
                    return Diag{DiagId::unknown_name, name->span,
                                "unknown name '" + spelling + "' at the form! application"};
                return interpret(binding->target, name->span, Access::normal, &env,
                                 OccurrenceRole::reference, binding->declaration);
            }
            std::optional<CompentRef> target;
            if (binding) {
                target = binding->target;
                if (auto failed = failed_bindings.find(*target); failed != failed_bindings.end())
                    return failed->second;
                if (auto retained = binding->retained_name;
                    retained && std::get<Name>(ctx[*retained]).spelling == spelling) {
                    record(name->span, *retained, OccurrenceRole::reference, binding->declaration);
                    return *retained;
                }
                const auto* slot = std::get_if<Name>(&ctx[*target]);
                if (!slot || slot->target)
                    record(name->span, slot ? *slot->target : *target, OccurrenceRole::reference,
                           binding->declaration);
            }
            auto id = ctx.intern_name(spelling, target);
            record(node.span, id, OccurrenceRole::definition);
            return id;
        }
        if (retain->resolve && !name && !std::holds_alternative<parser::Path>(parsent[inner].as))
            return Diag{DiagId::invalid_operation, node.span, "expected a name after @:"};
        return elaborate_compent(inner, env, retain->resolve ? Access::direct :
                                 access == Access::binding_name ? Access::binding_name : Access::raw);
    }
    if (auto group = std::get_if<parser::Group>(&node.as)) {
        if (group->inner)
            return elaborate_compent(*group->inner, env, access, constructed_region);
        return Compctx::unit;
    }
    if (auto fn = std::get_if<parser::Fn>(&node.as))
        return elaborate_fn(*fn, env, node.span);
    if (std::holds_alternative<parser::Mod>(node.as))
        return elaborate_mod(ref, node.span, env);
    if (auto constructor = std::get_if<parser::FnFromProto>(&node.as)) {
        auto prototype = resolve_compent(constructor->prototype, env);
        if (!prototype)
            return prototype.error();
        auto proto = std::get_if<FnProto>(&ctx[prototype->id]);
        if (!proto)
            return Diag{DiagId::invalid_operation, prototype->span, "expected fnproto before '=>'"};
        return fn_from_proto(*proto, constructor->body, env, node.span);
    }
    if (auto invocation = std::get_if<parser::Call>(&node.as))
        return call_fn(*invocation, env, node.span, {}, false, {}, nullptr, {},
                       node.operators.empty() ? std::nullopt : std::optional{node.operators.front()});
    if (auto pattern = std::get_if<parser::PattExpression>(&node.as)) {
        auto result = elaborate_patt(pattern->term, env);
        if (!result)
            return result.error();
        if (auto status = validate_patt(*result, node.span); !status)
            return status.error();
        return *result;
    }
    if (auto application = std::get_if<parser::PattApplication>(&node.as))
        return apply_patt(*application, env);
    if (auto concept_syntax = std::get_if<parser::Concept>(&node.as))
        return elaborate_concept(ref, *concept_syntax, env);
    if (auto external = std::get_if<parser::ExternalApplication>(&node.as))
        return external_application(*external, env, node.span, constructed_region);
    if (auto pattern = std::get_if<parser::LexicalPattern>(&node.as))
        return elaborate_lexical_pattern(*pattern, env);
    if (auto redirect = std::get_if<parser::RedirectScope>(&node.as))
        return redirect_scope(*redirect, env, node.span);
    if (auto application = std::get_if<parser::FormApplication>(&node.as))
        return apply_form(*application, env, node.span, constructed_region);
    if (std::holds_alternative<parser::Form>(node.as))
        return elaborate_form(ref, env);
    if (auto tuple = std::get_if<parser::Tuple>(&node.as))
        return elaborate_tuple(*tuple, env);
    if (auto list = std::get_if<parser::BarList>(&node.as))
        return elaborate_bar_list(ref, *list, env);
    if (auto type = std::get_if<parser::Type>(&node.as))
        return elaborate_type_expression(*type, env, node.span);
    if (std::holds_alternative<parser::MutableTarget>(node.as))
        return Diag{DiagId::invalid_operation, node.operators.front(),
                    "mut must qualify the target of a pointer; use 'let mut' for pointer storage"};
    if (auto pointer = std::get_if<parser::Pointer>(&node.as))
        return elaborate_pointer(*pointer, env);
    if (auto indirect = std::get_if<parser::Indirect>(&node.as))
        return elaborate_indirect(*indirect, env, node.span);
    if (auto slice = std::get_if<parser::Slice>(&node.as))
        return elaborate_slice(*slice, env, node.span);
    if (std::holds_alternative<parser::Subscript>(node.as))
        return elaborate_array(ref, env);
    if (auto init = std::get_if<parser::ArrayInit>(&node.as))
        return elaborate_array_init(*init, env, node.span);
    if (auto match = std::get_if<parser::Match>(&node.as))
        return elaborate_match(*match, env, node.span);
    if (auto branch = std::get_if<parser::Conditional>(&node.as))
        return conditional(*branch, env, node.span);
    if (auto exit = std::get_if<parser::Exit>(&node.as))
        return elaborate_exit(*exit, env, node.span);
    if (auto loop = std::get_if<parser::While>(&node.as))
        return elaborate_while(*loop, env, node.span);
    if (auto unary = std::get_if<parser::Unary>(&node.as))
        return unary_expression(*unary, env, node.span);
    if (auto change = std::get_if<parser::Update>(&node.as))
        return elaborate_update(*change, env, node.span);
    if (auto binary = std::get_if<parser::Binary>(&node.as))
        return binary_expression(*binary, env);
    if (auto let = std::get_if<parser::Let>(&node.as))
        return region(*let, env, node.span, constructed_region);
    if (auto assign = std::get_if<parser::Assignment>(&node.as))
        return assignment_value(*assign, env, true);
    if (auto op = std::get_if<parser::LogicalNot>(&node.as))
        return logical_not(*op, env, node.span);
    if (auto constant = std::get_if<parser::ConstExpr>(&node.as))
        return elaborate_constexpr(constant->operand, env);
    if (auto solve = std::get_if<parser::Solve>(&node.as)) {
        if (parsent.is_never_type(*solve))
            return Compctx::never_type;
        auto target = elaborate_compent(solve->operand, env, Access::raw);
        if (!target)
            return target.error();
        // Solving a name ends at the denoted compent, even if it is a constscope.
        if (std::holds_alternative<Name>(ctx[*target]))
            return resolve_name(*target, node.span, &env);
        if (std::holds_alternative<ConstScope>(ctx[*target]))
            return force_constscope(*target, node.span);
        if (std::holds_alternative<Concept>(ctx[*target]))
            return evaluate_concept(*target, node.span);
        if (const auto* symbol = std::get_if<Symbol>(&ctx[*target])) {
            Pack candidates;
            for (auto candidate : symbol->candidates)
                candidates.parts.push_back(candidate.id);
            return ctx.intern_pack(std::move(candidates));
        }
        return eval_constant({*target, node.span});
    }
    if (auto token = std::get_if<parser::LexicalToken>(&node.as))
        return ctx.add(LexicalToken{token->token});
    if (auto input = std::get_if<parser::LexicalInput>(&node.as))
        return ctx.add(LexicalTokens{std::make_shared<const std::vector<parser::Lexeme>>(input->tokens), node.span});
    semantic::LexicalScope local{&env};
    if (auto def = std::get_if<parser::Space>(&node.as))
        return space(def->body, local, node.span);
    if (std::holds_alternative<parser::ConstScope>(node.as))
        return elaborate_constscope(ref, env, access);
    if (auto block = std::get_if<parser::Scope>(&node.as))
        return elaborate_scope(*block, local, node.span, constructed_region);
    if (auto enumeration = std::get_if<parser::Enum>(&node.as))
        return elaborate_enum(*enumeration, env, node.span);
    if (auto syntax = std::get_if<parser::Union>(&node.as))
        return elaborate_union(*syntax, local, node.span);
    return elaborate_struct(std::get<parser::Struct>(node.as), local, node.span);
}

Result<Module> elaborate(const parser::Parsent& parsent, SemanticTrace* trace,
                         const Sources* sources, std::vector<Diag>* diagnostics,
                         std::vector<Diag>* warnings) {
    struct Prelude {
        Compctx ctx;
        semantic::LexicalScope builtins{nullptr};
    };
    static const auto bootstrap = []() -> Result<std::shared_ptr<const Prelude>> {
        auto state = std::make_shared<Prelude>();
        auto& ctx = state->ctx;
        auto& builtins = state->builtins;
        // The prelude uses type and fn constraints before Kinds is available.
        for (auto kind : {Kind::type, Kind::fn})
            ctx.register_kind(kind, Patt{.op = PattOp::shape, .shapes = aggregate_shape(kind)});
        std::vector<FnExport> exports;
        auto load = [&](std::string_view text, bool defaults) -> Status {
            auto parsed = parse(text);
            if (!parsed)
                return parsed.error();
            auto input = std::make_shared<const parser::Parsent>(std::move(*parsed));
            semantic::LexicalScope scope{&builtins};
            Elaborator elab(input, ctx, nullptr, nullptr, builtins, nullptr, exports, nullptr, defaults);
            auto result = elab.space(input->root, scope, {});
            if (!result)
                return result.error();
            if (!defaults)
                return bind_kinds(ctx, builtins, *result);
            for (const auto& item : std::get<Space>(ctx[*result]).exports)
                builtins.bindings.emplace_back(item.name, item.target);
            return std::monostate{};
        };
        if (auto status = load(prelude_source, true); !status)
            return status.error();
        if (auto status = load(kinds_source, false); !status)
            return status.error();
        auto signature = ctx.intern_type(FnType{{Compctx::bool_type}, Compctx::unit});
        auto assert_fn = ctx.add(Fn{signature, {}, {}, BuiltinFn::assert_});
        auto assert_form = ctx.add(Form{{builtin_kind(ctx, builtins, Kind::expr)},
                                        builtin_kind(ctx, builtins, Kind::literal), BuiltinForm::assert_});
        builtins.bindings.emplace_back("assert", assert_fn);
        builtins.bindings.emplace_back("assert_const", assert_form);
        return std::shared_ptr<const Prelude>{std::move(state)};
    }();
    if (!bootstrap)
        return bootstrap.error();
    Module module;
    module.ctx = (*bootstrap)->ctx;
    const auto& builtins = (*bootstrap)->builtins;
    semantic::LexicalScope root{&builtins};
    auto source = sources ? sources->syntax_for_elaboration() : std::make_shared<parser::Parsent>(parsent);
    Elaborator elaborator(source, module.ctx, trace, sources, builtins, warnings,
                          module.native_exports, source.get());
    module.syntax = source;
    if (sources && sources->entry().is_module()) {
        const auto end = sources->entry().text.size();
        auto exports = elaborator.space(source->root, root, {0, end}, true, diagnostics);
        if (!exports)
            return exports.error();

        for (auto binding : root.bindings) {
            if (auto name = std::get_if<Name>(&module.ctx[binding.target])) {
                if (!name->target)
                    continue;
                binding.target = *name->target;
            }
            module.bindings.push_back(std::move(binding));
        }

        module.entry.result = Compctx::unit;
        auto entry = find_binding(module.bindings, "main");
        auto fn = entry ? std::get_if<Fn>(&module.ctx[entry->target]) : nullptr;
        if (!fn || !fn->body || !fn->parameters.empty()) {
            module.entry_error = Diag{DiagId::invalid_module,
                entry ? entry->declaration.value_or(Span{end, end}) : Span{end, end},
                "running a module requires a parameterless fn main"};
        } else {
            auto span = entry->declaration.value_or(Span{end, end});
            auto result = type_as<FnType>(module.ctx[fn->signature]).result;
            auto call = module.ctx.add(Expr{result, FnCall{EntRef{entry->target, span}, {}}});
            module.entry.tail = EntRef{call, span};
            module.entry.result = result;
        }
    } else {
        auto entry = elaborator.body(source->root, root, diagnostics);
        if (!entry)
            return entry.error();
        module.entry = std::move(entry).value();
        module.bindings = std::move(root.bindings);
    }
    if (auto status = validate_exports(module.native_exports, module.ctx, diagnostics); !status)
        return status.error();
    return module;
}
} // namespace islang
