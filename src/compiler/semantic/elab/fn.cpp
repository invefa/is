#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_fn(const parser::Fn& form, const semantic::Scope& env,
                                            Span span, bool defer_body) {
    FnType                   signature{};
    std::vector<std::string> names;
    std::vector<std::optional<Span>> declarations;
    std::vector<CompentRef>  parameters;
    semantic::Scope          local{&env};
    bool                     named = false;
    for (const auto& parameter : form.parameters) {
        auto type = elaborate_type(parameter.type, env);
        if (!type)
            return type.error();
        signature.parameters.push_back(*type);
        if (form.body && !is_stored_value(ctx.value_type_of(*type)))
            return Diag{DiagId::invalid_operation, span, "fn parameter type has no runtime storage"};
        named |= parameter.name.has_value();
        names.push_back(parameter.name ? parameter.name->text : "");
        declarations.push_back(parameter.name ? std::optional{parameter.name->span} : std::nullopt);
        auto slot = ctx.add(Region{*type, RegionAccess::immutable, {}});
        owned.insert(slot);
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
    if (form.result) {
        auto result = elaborate_compent(*form.result, env);
        if (!result)
            return result.error();
        if (const auto* proto = std::get_if<FnProto>(&ctx[*result])) {
            signature.result = proto->signature;
            if (!form.body) {
                // A nested signature carries the names of its own parameter group.
                auto syntax = *form.result;
                while (const auto* group = std::get_if<parser::Group>(&parsent[syntax].as)) {
                    if (!group->inner)
                        break;
                    syntax = *group->inner;
                }
                if (std::holds_alternative<parser::Fn>(parsent[syntax].as))
                    result_proto = *result;
            }
        } else if (ctx.is_type(*result)) {
            signature.result = *result;
        } else {
            return Diag{DiagId::expected_type, parsent[*form.result].span, "expected type"};
        }
    }
    auto type = ctx.intern_type(std::move(signature));
    if (!form.body) {
        auto id = named || result_proto
            ? ctx.add(FnProto{type, std::move(names), std::move(declarations), result_proto})
            : type;
        record(span, id, OccurrenceRole::definition);
        return id;
    }
    auto   id = ctx.add(Fn{type, std::move(parameters), {}, {}, {}, std::move(names)});
    record(span, id, OccurrenceRole::definition);
    FnBody body{*form.body, std::move(local), !form.result, span};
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
                                             const semantic::Scope& env, Span span) {
    const auto description = proto;
    const auto signature = std::get<FnType>(ctx[description.signature]);
    semantic::Scope local{&env};
    std::vector<CompentRef> parameters;
    for (std::size_t i = 0; i < signature.parameters.size(); ++i) {
        auto type = signature.parameters[i];
        if (!is_stored_value(ctx.value_type_of(type)))
            return Diag{DiagId::invalid_operation, span, "fn parameter type has no runtime storage"};
        auto slot = ctx.add(Region{type, RegionAccess::immutable, {}});
        owned.insert(slot);
        parameters.push_back(slot);
        const auto& name = description.names[i];
        if (!name.empty() && name != "_")
            local.bindings.emplace_back(name, slot, i < description.declarations.size() ?
                                         description.declarations[i] : std::nullopt);
    }
    auto id = ctx.add(Fn{description.signature, std::move(parameters), {}, {}, {}, description.names});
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
    auto signature = std::get<FnType>(ctx[std::get<Fn>(ctx[id]).signature]);
    auto expected = description.infer_result ? std::nullopt : std::optional{signature.result};
    semantic::ExitTarget target{ExitKind::return_, ExitId{next_exit++}, expected};
    auto                 env = description.environment;
    env.exit_target          = &target;
    auto body                = [&]() -> Result<EntRef> {
        if (auto ref = std::get_if<parser::ParsentRef>(&description.definition))
            return runtime_value(*ref, env, expected);
        semantic::Scope local{&env};
        auto scope = this->body(std::get<parser::Scope>(description.definition), local, nullptr, expected);
        if (!scope)
            return scope.error();
        auto result = ctx.add(Scope{std::move(scope).value()});
        if (expected && std::holds_alternative<Sum>(ctx[*expected]))
            return inject_sum({result, description.location}, *expected);
        return EntRef{result, description.location};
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

Result<CompentRef> Elaborator::call_fn(const parser::Call& form,
                                       const semantic::Scope& env, Span span) {
    auto callee = use(form.callee, env);
    if (!callee)
        return callee.error();
    const auto& target = ctx[callee->id];
    if (auto signature = std::get_if<FnType>(&target)) {
        if (signature->parameters.size() != form.arguments.size())
            return Diag{DiagId::invalid_operation, span, "wrong number of fnproto parameter names: expected " +
                        std::to_string(signature->parameters.size()) + ", found " +
                        std::to_string(form.arguments.size())};
        std::vector<std::string> names;
        std::vector<std::optional<Span>> declarations;
        std::set<std::string_view> used;
        for (auto argument : form.arguments) {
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
        return construct_variant(callee->id, form, env, span);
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
    auto callable = type ? std::get_if<FnType>(&ctx[*type]) : nullptr;
    if (!callable)
        return Diag{DiagId::invalid_operation, callee->span,
                    "expected callable fn, found " + ctx.describe_compent(callee->id)};
    auto signature = *callable;
    auto builtin = fn ? fn->builtin : std::nullopt;
    const bool direct = fn != nullptr;
    if (signature.parameters.size() != form.arguments.size())
        return Diag{DiagId::invalid_operation, span, "wrong argument count: expected " + std::to_string(signature.parameters.size()) +
                    ", found " + std::to_string(form.arguments.size())};
    FnCall invocation{as_value(*callee), {}};
    for (auto argument : form.arguments) {
        auto value =
            runtime_value(argument, env, signature.parameters[invocation.arguments.size()]);
        if (!value)
            return value.error();
        const auto position = invocation.arguments.size();
        if (const auto actual = *ctx.type_of_value(value->id); actual != signature.parameters[position])
            return type_mismatch(value->span,
                "argument type mismatch for argument " + std::to_string(position + 1),
                signature.parameters[position], actual);
        invocation.arguments.push_back(*value);
    }
    if (builtin == BuiltinFn::assert_)
        return ctx.add(Expr{Compctx::unit, Assert{invocation.arguments.front()}});
    if (direct) {
        if (auto status = complete_fn(callee->id); !status)
            return status.error();
    }
    return ctx.add(Expr{signature.result, std::move(invocation)});
}
} // namespace islang
