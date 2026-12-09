#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>

namespace islang {
namespace {
Result<ScalarIntrinsic> fn_intrinsic(const parser::Name& name, const FnType& signature, const Compctx& ctx) {
    static const std::map<std::string_view, ScalarIntrinsic> implementations{
        {"add", BinaryOp::add}, {"subtract", BinaryOp::subtract}, {"multiply", BinaryOp::multiply},
        {"divide", BinaryOp::divide}, {"remainder", BinaryOp::remainder}, {"bit_and", BinaryOp::bit_and},
        {"bit_or", BinaryOp::bit_or}, {"bit_xor", BinaryOp::bit_xor}, {"shift_left", BinaryOp::shift_left},
        {"shift_right", BinaryOp::shift_right}, {"equal", Relation::equal}, {"unequal", Relation::unequal},
        {"less", Relation::less}, {"greater", Relation::greater}, {"less_equal", Relation::less_equal},
        {"greater_equal", Relation::greater_equal},
    };
    const auto found = implementations.find(name.text);
    if (found == implementations.end())
        return Diag{DiagId::invalid_operation, name.span, "unknown compiler fn implementation '" + name.text + "'"};
    if (signature.parameters.size() == 2 && signature.tail == parser::ParameterTail::none) {
        const auto left = ctx.basetype_kind(signature.parameters[0]);
        const auto right = ctx.basetype_kind(signature.parameters[1]);
        if (const auto* op = std::get_if<BinaryOp>(&found->second)) {
            if (left == ValueType::boolean && right == left && *op == BinaryOp::bit_xor &&
                signature.result == Compctx::bool_type)
                return found->second;
            if (signature.result == signature.parameters[0] && (bitwise(*op)
                ? is_integer(left) && is_integer(right) && (left == right || shifting(*op))
                : is_number(left) && left == right))
                return found->second;
        } else {
            const auto relation = std::get<Relation>(found->second);
            const bool equality = relation == Relation::equal || relation == Relation::unequal;
            if (signature.result == Compctx::bool_type && left == right &&
                (equality ? is_scalar(left) : is_number(left) || left == ValueType::character))
                return found->second;
        }
    }
    return Diag{DiagId::invalid_operation, name.span, "fn signature does not match compiler implementation '" + name.text + "'"};
}
} // namespace
Result<std::vector<parser::ParsentRef>> Elaborator::route_argument(std::vector<parser::ParsentRef> inputs,
    parser::ParsentRef inserted, Span span, std::span<const std::size_t> inferred,
    std::span<const std::size_t> external, std::span<const std::optional<CompentRef>> defaults) {
    const auto hole = [&](parser::ParsentRef ref) {
        const auto* name = std::get_if<parser::Name>(&parsent[ref].as);
        return name && !name->builtin && name->text == "_";
    };
    std::optional<std::size_t> explicit_seat, required_seat;
    bool saw_hole = false;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto* group = std::get_if<parser::Group>(&parsent[inputs[i]].as);
        if (group && group->inner && hole(*group->inner)) {
            if (explicit_seat)
                return Diag{DiagId::invalid_operation, span, "only one explicit insertion seat is allowed"};
            explicit_seat = i;
        } else if (hole(inputs[i])) {
            saw_hole = true;
            if (!required_seat && !std::ranges::binary_search(inferred, i) &&
                !std::ranges::binary_search(external, i) && (i >= defaults.size() || !defaults[i]))
                required_seat = i;
        }
    }
    if (auto seat = explicit_seat ? explicit_seat : required_seat)
        inputs[*seat] = inserted;
    else if (!saw_hole)
        inputs.insert(inputs.begin(), inserted);
    else
        return Diag{DiagId::invalid_operation, span, "no insertion seat; use '(_)' to select an optional parameter"};
    if (trace)
        trace->routed_arguments.insert_or_assign(std::pair{span.begin, span.end}, inputs);
    return inputs;
}

Result<CompentRef> Elaborator::elaborate_fn(const parser::Fn& declaration_syntax, const semantic::LexicalScope& env,
                                            Span span, bool defer_body) {
    if (declaration_syntax.operator_pattern) {
        auto signature = operator_signature(*declaration_syntax.operator_pattern);
        if (!signature)
            return signature.error();
        auto lowered = declaration_syntax;
        lowered.operator_pattern.reset();
        lowered.parameters = std::move(signature->parameters);
        return elaborate_fn(lowered, env, span, defer_body);
    }
    FnType                   signature{};
    std::vector<std::string> names;
    std::vector<std::optional<Span>> declarations;
    std::vector<CompentRef>  parameters;
    std::vector<std::size_t> external;
    std::vector<std::optional<CompentRef>> defaults;
    semantic::LexicalScope          local{&env};
    bool                     named = false;
    using parser::ParameterTail;
    for (const auto& parameter : declaration_syntax.parameters) {
        if (parameter.tail != ParameterTail::none) {
            if (signature.tail != ParameterTail::none)
                return Diag{DiagId::invalid_operation, span, "only one variadic parameter is allowed per fn group"};
            signature.tail = parameter.tail;
            if (parameter.tail == ParameterTail::rest)
                break;
            signature.repeated = signature.parameters.size();
        }
        if (parameter.external)
            external.push_back(signature.parameters.size());
        auto type = elaborate_type(parameter.type, env);
        if (!type)
            return type.error();
        signature.parameters.push_back(*type);
        defaults.emplace_back();
        if (parameter.initial) {
            auto initial = runtime_value(*parameter.initial, env, *type);
            if (!initial)
                return initial.error();
            if (ctx.type_of_value(initial->id) != *type)
                return type_mismatch(initial->span, "fn default type mismatch", *type,
                    ctx.type_of_value(initial->id).value_or(Compctx::never_type));
            auto constant = eval_constant(*initial);
            if (!constant)
                return constant.error();
            defaults.back() = *constant;
        }
        if (declaration_syntax.body && !is_stored_value(isvm::type_representation(*type, ctx)))
            return Diag{DiagId::invalid_operation, span, "fn parameter type has no runtime storage"};
        named |= parameter.name.has_value();
        names.push_back(parameter.name ? parameter.name->text : "");
        declarations.push_back(parameter.name ? std::optional{parameter.name->span} : std::nullopt);
        const auto storage = parameter.tail == ParameterTail::repeat
            ? ctx.intern_type(Slice{*type}) : *type;
        auto slot = ctx.add(Region{storage, RegionAccess::immutable, {}});
        adopt_region(slot);
        parameters.push_back(slot);
        if (parameter.name && parameter.name->text != "_") {
            if (lookup(local.bindings, parameter.name->text))
                return Diag{DiagId::duplicate_binding, parameter.name->span, "duplicate parameter"};
            local.bindings.emplace_back(parameter.name->text, slot, parameter.name->span);
            record(parameter.name->span, slot, OccurrenceRole::parameter);
        }
    }
    // The temporary signature exposes the parameter types during elaboration.
    signature.result = Compctx::never_type;
    std::optional<CompentRef> result_proto;
    if (declaration_syntax.result) {
        auto result = elaborate_compent(*declaration_syntax.result, env);
        if (!result)
            return result.error();
        if (const auto* proto = std::get_if<FnProto>(&ctx[*result])) {
            signature.result = proto->signature;
            if (!declaration_syntax.body) {
                // A nested signature carries the names of its own parameter group.
                auto syntax = *declaration_syntax.result;
                while (const auto* group = std::get_if<parser::Group>(&parsent[syntax].as)) {
                    if (!group->inner)
                        break;
                    syntax = *group->inner;
                }
                if (std::holds_alternative<parser::Fn>(parsent[syntax].as))
                    result_proto = *result;
            }
        } else if (ctx.is_type(*result)) {
            if (std::get<Type>(ctx[*result]).stub)
                return Diag{DiagId::expected_type, parsent[*declaration_syntax.result].span, "type stub has no implementation"};
            signature.result = *result;
        } else {
            return Diag{DiagId::expected_type, parsent[*declaration_syntax.result].span, "expected type"};
        }
    }
    auto type = ctx.intern_type(std::move(signature));
    if (!declaration_syntax.body) {
        auto id = named || result_proto
            ? ctx.add(FnProto{type, std::move(names), std::move(declarations), result_proto, external,
                             std::move(defaults)})
            : type;
        record(span, id, OccurrenceRole::definition);
        return id;
    }
    Fn definition{type, std::move(parameters), {}, {}, {}, std::move(names), external, std::move(defaults)};
    if (const auto* stub = std::get_if<parser::Stub>(&parsent[*declaration_syntax.body].as)) {
        if (!stub->implementation) {
            if (warnings)
                warnings->push_back({DiagId::invalid_operation, span, "fn stub has no implementation", Severity::note});
            definition.stub = true;
        } else {
            const auto& signature = type_as<FnType>(ctx[type]);
            const auto result = signature.result;
            auto intrinsic = fn_intrinsic(*stub->implementation, signature, ctx);
            if (!intrinsic)
                return intrinsic.error();
            definition.intrinsic = *intrinsic;
            auto left = read_value({definition.parameters[0], span});
            auto right = read_value({definition.parameters[1], span});
            definition.body = EntRef{scalar_expression(*intrinsic, result, left, right, span), span};
        }
        const auto id = ctx.add(std::move(definition));
        record(span, id, OccurrenceRole::definition);
        return id;
    }
    auto id = ctx.add(std::move(definition));
    record(span, id, OccurrenceRole::definition);
    FnBody body{*declaration_syntax.body, std::move(local), !declaration_syntax.result, span};
    if (defer_body) {
        // The surrounding space can resolve aliases as soon as it has the signature.
        pending_fns.emplace(id, std::move(body));
    } else {
        pending_fns.emplace(id, std::move(body));
        if (auto status = complete_fn(id); !status)
            return status.error();
    }
    return id;
}

Result<CompentRef> Elaborator::fn_from_proto(const FnProto& proto, FnDefinition definition,
                                             const semantic::LexicalScope& env, Span span) {
    const auto description = proto;
    const auto signature = type_as<FnType>(ctx[description.signature]);
    semantic::LexicalScope local{&env};
    std::vector<CompentRef> parameters;
    for (std::size_t i = 0; i < signature.parameters.size(); ++i) {
        auto type = signature.parameters[i];
        if (!is_stored_value(isvm::type_representation(type, ctx)))
            return Diag{DiagId::invalid_operation, span, "fn parameter type has no runtime storage"};
        const auto storage = signature.repeated == i
            ? ctx.intern_type(Slice{type}) : type;
        auto slot = ctx.add(Region{storage, RegionAccess::immutable, {}});
        adopt_region(slot);
        parameters.push_back(slot);
        const auto& name = description.names[i];
        if (!name.empty() && name != "_")
            local.bindings.emplace_back(name, slot, i < description.declarations.size() ?
                                         description.declarations[i] : std::nullopt);
    }
    auto id = ctx.add(Fn{description.signature, std::move(parameters), {}, {}, {}, description.names,
                         description.external, description.defaults});
    if (description.result_proto) {
        const auto& next = std::get<FnProto>(ctx[*description.result_proto]);
        auto result = fn_from_proto(next, std::move(definition), local, span);
        if (!result)
            return result.error();
        ctx.complete_fn(id, EntRef{*result, span}, std::nullopt);
    } else {
        pending_fns.emplace(id, FnBody{std::move(definition), std::move(local), false, span});
        if (auto status = complete_fn(id); !status)
            return status.error();
    }
    record(span, id, OccurrenceRole::definition);
    return id;
}

Status Elaborator::complete_fn(CompentRef id) {
    auto pending = pending_fns.extract(id);
    if (pending.empty())
        return std::monostate{};

    if (pending.mapped().infer_result)
        inferring_fns.insert(id);
    auto status = elaborate_fn_body(id, pending.mapped());
    inferring_fns.erase(id);
    return status;
}

Status Elaborator::elaborate_fn_body(CompentRef id, const FnBody& description) {
    const OperatorStage stage{constexpr_operators, false};
    auto signature = type_as<FnType>(ctx[std::get<Fn>(ctx[id]).signature]);
    auto expected = description.infer_result ? std::nullopt : std::optional{signature.result};
    semantic::ExitTarget target{ExitKind::return_, ExitId{next_exit++}, expected};
    auto                 env = description.environment;
    env.exit_target = &target;
    env.bindings.emplace_back("_", id, description.location);
    env.references.definition_boundary = true;
    auto elaborate_body = [&](const parser::Scope& syntax) -> Result<EntRef> {
        semantic::LexicalScope local{&env};
        auto scope = this->body(syntax, local, nullptr, expected);
        if (!scope)
            return scope.error();
        auto result = ctx.add(Scope{std::move(scope).value()});
        if (expected && has_type<SumType>(ctx[*expected]))
            return inject_sum({result, description.location}, *expected);
        return EntRef{result, description.location};
    };
    auto body = [&]() -> Result<EntRef> {
        if (auto ref = std::get_if<parser::ParsentRef>(&description.definition)) {
            if (auto scope = std::get_if<parser::Scope>(&parsent[*ref].as);
                scope && scope->introduces_done)
                return runtime_value(*ref, env, expected);
            parser::Scope syntax;
            syntax.tail = *ref;
            return elaborate_body(syntax);
        }
        return elaborate_body(std::get<parser::Scope>(description.definition));
    }();
    if (!body)
        return body.error();

    auto tail_type = *ctx.type_of_value(body->id);
    auto result_type = target.type.value_or(tail_type);
    if (tail_type != result_type && tail_type != Compctx::never_type) {
        auto span = body->span;
        if (const auto* scope = std::get_if<Scope>(&ctx[body->id]); scope && scope->body.tail)
            span = scope->body.tail->span;
        return type_mismatch(span, "fn result type mismatch", result_type, tail_type);
    }

    if (description.infer_result) {
        signature.result = result_type;
        auto type = ctx.intern_type(std::move(signature));
        ctx.set_fn_signature(id, type);
        record_type_path(description.location, result_type, *description.environment.parent);
    }
    ctx.complete_fn(id, *body, target.used ? std::optional{target.id} : std::nullopt);
    return std::monostate{};
}

Result<CompentRef> Elaborator::apply_form_for_call(const parser::FormApplication& application,
    CompentRef callee, const parser::Call& call, const semantic::LexicalScope& env, Span span) {
    const auto* candidate = std::get_if<Form>(&ctx[callee]);
    if (!candidate || candidate->inferred.empty() || application.explicit_expansion)
        return apply_form(application, env, span, nullptr, callee);
    const auto form = *candidate;
    const auto& body = std::get<FormBody>(form.body);
    if (std::get<parser::Form>((*body.source)[body.definition].as).expanding)
        return Diag{DiagId::invalid_operation, span, "form! requires an explicit '!<' application"};
    auto arguments = application.arguments;
    if (application.inserted) {
        auto routed = route_argument(std::move(arguments), *application.inserted, span,
                                     form.inferred, form.external, form.defaults);
        if (!routed)
            return routed.error();
        arguments = std::move(routed).value();
    }
    auto result = apply_inferred_form(form, arguments, env, span, nullptr, &call);
    if (!result)
        return result.error();
    record(span, *result, OccurrenceRole::expression);
    if (trace)
        trace->form_calls.push_back({span, parsent[application.callee].span, *result});
    return result;
}

Result<CompentRef> Elaborator::call_fn(const parser::Call& syntax,
                                       const semantic::LexicalScope& env, Span span,
                                       std::optional<CompentRef> known_callee, bool check_only,
                                       std::span<const CompentRef> operator_parameters,
                                       std::optional<CompentRef>* implementation, std::optional<EntRef> receiver,
                                       std::optional<Span> operator_site) {
    std::vector<std::pair<const parser::FormApplication*, Span>> groups;
    auto head_ref = syntax.callee;
    if (!known_callee) {
        while (const auto* application = std::get_if<parser::FormApplication>(&parsent[head_ref].as)) {
            if (application->explicit_expansion)
                break;
            groups.emplace_back(application, parsent[head_ref].span);
            head_ref = application->callee;
        }
    }
    auto specialize = [&](Elaborator& elab, CompentRef id) -> Result<CompentRef> {
        for (auto it = groups.rbegin(); it != groups.rend(); ++it) {
            auto result = std::next(it) == groups.rend()
                ? elab.apply_form_for_call(*it->first, id, syntax, env, it->second)
                : elab.apply_form(*it->first, env, it->second, nullptr, id);
            if (!result)
                return result.error();
            id = *result;
        }
        return id;
    };
    auto callee = [&]() -> Result<EntRef> {
        if (known_callee)
            return EntRef{*known_callee, parsent[syntax.callee].span};
        if (!groups.empty()) {
            auto entity = resolve_compent(head_ref, env);
            if (!entity)
                return entity.error();
            if (std::holds_alternative<Symbol>(ctx[entity->id]))
                return *entity;
            auto output = specialize(*this, entity->id);
            if (!output)
                return output.error();
            return EntRef{*output, parsent[syntax.callee].span};
        }
        return resolve_compent(syntax.callee, env);
    }();
    if (!callee)
        return callee.error();
    auto head = parsent[head_ref].span;
    if (const auto* path = std::get_if<parser::Path>(&parsent[head_ref].as))
        head = path->names.back().span;
    if (const auto* symbol = std::get_if<Symbol>(&ctx[callee->id])) {
        return select_overload(*symbol, env, span, [&](Elaborator& elab, EntRef candidate, bool checking) -> Result<CompentRef> {
            auto id = specialize(elab, candidate.id);
            if (!id)
                return id.error();
            std::optional<CompentRef> fn;
            auto result = elab.call_fn(syntax, env, span, *id, check_only || checking, operator_parameters, &fn);
            if (result && !checking && !check_only)
                elab.record_overload(head, callee->id, candidate.id, true,
                    fn != candidate.id ? fn : std::nullopt);
            return result;
        });
    }
    const bool form_call = !groups.empty() || std::holds_alternative<Form>(ctx[callee->id]);
    for (std::size_t depth = 0; const auto* candidate = std::get_if<Form>(&ctx[callee->id]); ++depth) {
        if (depth == 64)
            return Diag{DiagId::invalid_operation, span, "call forwarding exceeds the form application depth limit"};
        const auto form = *candidate;
        const auto* body = std::get_if<FormBody>(&form.body);
        if (!body || std::get<parser::Form>((*body->source)[body->definition].as).expanding)
            return Diag{DiagId::invalid_operation, span, "form application requires '<...>'"};
        if (form.inferred.empty() &&
            (form.parameters.size() != form.defaults.size() ||
             std::ranges::any_of(form.defaults, [](const auto& value) { return !value; })))
            return Diag{DiagId::invalid_operation, span, "form application requires '<...>'"};
        auto output = apply_inferred_form(form, {}, env, span, nullptr, &syntax, false, operator_parameters);
        if (!output)
            return output.error();
        if (trace && depth == 0 && !std::holds_alternative<parser::FormApplication>(parsent[syntax.callee].as)) {
            const auto count = form.parameters.size();
            auto [entry, fresh] = trace->implicit_form_arguments.try_emplace(std::pair{span.begin, span.end}, count);
            if (!fresh && entry->second != count)
                entry->second.reset();
            trace->form_calls.push_back({span, parsent[syntax.callee].span, *output});
        }
        callee = EntRef{*output, callee->span};
    }
    const auto& target = ctx[callee->id];
    if (!operator_parameters.empty() && !std::holds_alternative<Fn>(target))
        return Diag{DiagId::invalid_operation, span, "operator form must produce a fn"};
    if (auto signature = type_if<FnType>(&target)) {
        if (signature->parameters.size() != syntax.arguments.size())
            return Diag{DiagId::invalid_operation, span, "wrong number of fnproto parameter names: expected " +
                        std::to_string(signature->parameters.size()) + ", found " +
                        std::to_string(syntax.arguments.size())};
        std::vector<std::string> names;
        std::vector<std::optional<Span>> declarations;
        std::set<std::string_view> used;
        for (auto argument : syntax.arguments) {
            auto name = std::get_if<parser::Name>(&parsent[argument].as);
            if (!name)
                return Diag{DiagId::expected_name, parsent[argument].span, "expected a parameter name"};
            if (name->text != "_" && !used.insert(name->text).second)
                return Diag{DiagId::duplicate_binding, name->span, "duplicate parameter"};
            names.push_back(name->text);
            declarations.push_back(name->span);
        }
        if (trace) {
            // These declarations describe parameter regions before a fn body is attached.
            const auto types = signature->parameters;
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (names[i] == "_")
                    continue;
                auto parameter = ctx.add(Region{types[i], RegionAccess::immutable, {}});
                record(*declarations[i], parameter, OccurrenceRole::parameter);
            }
        }
        return ctx.add(FnProto{callee->id, std::move(names), std::move(declarations)});
    }
    if (std::holds_alternative<EnumVariant>(target))
        return construct_variant(callee->id, syntax, env, span);
    if (trace && !form_definitions.empty()) {
        // A dependent call site can denote a function in another application.
        auto& site = trace->enum_calls[{span.begin, span.end}];
        site.saw_function = true;
        site.selection.reset();
    }
    if (std::holds_alternative<Form>(target))
        return Diag{DiagId::invalid_operation, span, "form application requires '<...>'"};
    auto fn = std::get_if<Fn>(&target);
    auto type = ctx.type_of_value(callee->id);
    auto callable = type ? type_if<FnType>(&ctx[*type]) : nullptr;
    if (!callable) {
        if (!known_callee && type && operator_site) {
            auto overload = dispatch_operator("(", syntax, env, *operator_site, *callee);
            if (!overload)
                return overload.error();
            if (*overload)
                return **overload;
        }
        return Diag{DiagId::invalid_operation, callee->span,
                    "expected callable fn, found " + ctx.describe_compent(callee->id)};
    }
    auto signature = *callable;
    if (!operator_parameters.empty() && (signature.tail != parser::ParameterTail::none ||
        !std::ranges::equal(signature.parameters, operator_parameters)))
        return Diag{DiagId::invalid_operation, span,
                    "operator form must produce a fn with the parameter types in its registration pattern"};
    auto builtin = fn ? fn->builtin : std::nullopt;
    auto intrinsic = fn ? fn->intrinsic : std::nullopt;
    if (fn && fn->stub && !check_only)
        return Diag{DiagId::invalid_operation, span, "cannot call a fn stub without an implementation"};
    const auto defaults = fn ? fn->defaults : std::vector<std::optional<CompentRef>>{};
    auto arguments = syntax.arguments;
    if (syntax.inserted) {
        std::vector<std::size_t> external;
        if (fn)
            for (auto position : fn->external)
                if (!receiver || position != 0)
                    external.push_back(position - (receiver ? 1 : 0));
        auto routed = route_argument(std::move(arguments), *syntax.inserted, span, {}, external,
            std::span<const std::optional<CompentRef>>{defaults}.subspan(receiver && !defaults.empty() ? 1 : 0));
        if (!routed)
            return routed.error();
        arguments = std::move(routed).value();
    }
    const bool direct = fn != nullptr;
    if (signature.tail == parser::ParameterTail::rest)
        return Diag{DiagId::invalid_operation, span, "unconstrained variadic fn calls have no defined calling convention"};
    const auto fixed = signature.parameters.size() - (signature.repeated ? 1 : 0);
    auto count_error = [&](std::size_t count) {
        return Diag{DiagId::invalid_operation, span, "wrong argument count: expected " +
            (signature.repeated ? std::string("at least ") : std::string{}) +
            std::to_string(fixed) + ", found " + std::to_string(count)};
    };

    std::vector<std::variant<parser::ParsentRef, EntRef, SemTree>> inputs;
    std::size_t arity = receiver ? 1 : 0;
    if (receiver)
        inputs.emplace_back(*receiver);
    for (auto argument : arguments) {
        SemTree preparation;
        auto expanded = expand_tuple(argument, env, preparation);
        if (!expanded)
            return expanded.error();
        if (!*expanded) {
            inputs.emplace_back(argument);
            ++arity;
            continue;
        }
        if (!preparation.statements.empty())
            inputs.emplace_back(std::move(preparation));
        for (auto part : (**expanded).parts)
            inputs.emplace_back(part);
        arity += (**expanded).parts.size();
    }
    // A trailing omission is valid only if each missing fixed slot has a default.
    while (arity < fixed && !defaults.empty()) {
        const auto parameter = signature.repeated && arity >= *signature.repeated ? arity + 1 : arity;
        if (!defaults[parameter])
            break;
        inputs.emplace_back(EntRef{*defaults[parameter], span});
        ++arity;
    }
    if (arity < fixed || (!signature.repeated && arity != fixed))
        return count_error(arity);

    const auto count = arity - fixed;
    SemTree program;
    FnCall invocation{read_value(*callee), {}};
    std::vector<EntRef> repeated;
    bool pack_ready = false;
    auto finish_repeat = [&]() {
        const auto element = signature.parameters[*signature.repeated];
        const auto type = ctx.intern_type(Array{element, static_cast<std::int64_t>(repeated.size())});
        const auto array = ctx.add(ArrayInit{type, std::move(repeated)});
        const auto slice = ctx.intern_type(Slice{element});
        const auto view = ctx.add(Expr{slice, SliceRange{{array, span}, {}, {}}});
        invocation.arguments.push_back({view, span});
        repeated.clear();
        pack_ready = true;
    };

    std::size_t position = 0;
    for (const auto& input : inputs) {
        if (const auto* preparation = std::get_if<SemTree>(&input)) {
            if (program.statements.empty()) {
                if (!builtin && !intrinsic)
                    invocation.callee = stage_value(invocation.callee, program);
                for (auto& part : invocation.arguments)
                    part = stage_value(part, program);
                for (auto& part : repeated)
                    part = stage_value(part, program);
            }
            program.statements.insert(program.statements.end(),
                preparation->statements.begin(), preparation->statements.end());
            continue;
        }
        auto parameter = position;
        if (signature.repeated && position >= *signature.repeated) {
            const auto after = *signature.repeated + count;
            if (position < after)
                parameter = *signature.repeated;
            else {
                if (!pack_ready)
                    finish_repeat();
                parameter = position - count + 1;
            }
        }
        const auto expected = signature.parameters[parameter];
        auto value = [&]() -> Result<EntRef> {
            if (const auto* resolved = std::get_if<EntRef>(&input))
                return *resolved;
            const auto argument = std::get<parser::ParsentRef>(input);
            const auto* omitted = std::get_if<parser::Name>(&parsent[argument].as);
            if (omitted && !omitted->builtin && omitted->text == "_" &&
                signature.repeated != parameter && !defaults.empty() && defaults[parameter])
                return EntRef{*defaults[parameter], omitted->span};
            return runtime_value(argument, env, expected);
        }();
        if (!value)
            return value.error();
        if (const auto actual = ctx.type_of_value(value->id); actual != expected)
            return type_mismatch(value->span, "argument type mismatch for argument " +
                std::to_string(position + 1), expected, actual.value_or(Compctx::never_type));
        auto& arguments = signature.repeated == parameter ? repeated : invocation.arguments;
        arguments.push_back(program.statements.empty() ? read_value(*value) : stage_value(*value, program));
        ++position;
    }
    if (signature.repeated && !pack_ready)
        finish_repeat();
    if (check_only)
        return Compctx::unit;
    if (direct) {
        if (auto status = complete_fn(callee->id); !status)
            return status.error();
        signature.result = type_as<FnType>(ctx[std::get<Fn>(ctx[callee->id]).signature]).result;
        if (implementation)
            *implementation = callee->id;
    }
    if (trace && !known_callee && form_call)
        trace->fn_form_calls.emplace(head.begin, head.end);
    auto result = builtin == BuiltinFn::assert_
        ? ctx.add(Expr{Compctx::unit, Assert{invocation.arguments.front()}})
        : intrinsic ? scalar_expression(*intrinsic, signature.result, invocation.arguments[0], invocation.arguments[1], span)
                    : ctx.add(Expr{signature.result, std::move(invocation)});
    if (program.statements.empty())
        return result;
    program.tail = EntRef{result, span};
    program.result = signature.result;
    return ctx.add(Scope{std::move(program)});
}
} // namespace islang
