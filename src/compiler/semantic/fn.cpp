#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_fn(const parser::Fn& form, const semantic::Scope& env,
                                            Span span, bool defer_body) {
    FnType                   signature{};
    std::vector<std::string> names;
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
    auto result = elaborate_type(form.result, env);
    if (!result)
        return result.error();
    signature.result = *result;
    auto type        = ctx.intern_type(std::move(signature));
    if (!form.body) {
        auto id = named ? ctx.add(FnProto{type, std::move(names)}) : type;
        record(span, id, OccurrenceRole::definition);
        return id;
    }
    auto   id = ctx.add(Fn{type, std::move(parameters), {}});
    record(span, id, OccurrenceRole::definition);
    FnBody body{*form.body, std::move(local)};
    if (defer_body) {
        // The surrounding space can resolve aliases as soon as it has the signature.
        pending_fns.emplace(id, std::move(body));
    } else if (auto status = elaborate_fn_body(id, body); !status) {
        return status.error();
    }
    return id;
}

Status Elaborator::complete_fn(CompentRef id) {
    auto pending = pending_fns.extract(id);
    if (pending.empty())
        return std::monostate{};

    // Reentry can reference the signature while this body is being elaborated.
    return elaborate_fn_body(id, pending.mapped());
}

Status Elaborator::elaborate_fn_body(CompentRef id, const FnBody& description) {
    auto                 signature = std::get<Fn>(ctx[id]).signature;
    auto                 result    = std::get<FnType>(ctx[signature]).result;
    semantic::ExitTarget target{ExitKind::return_, ExitId{next_exit++}, result};
    auto                 env = description.environment;
    env.exit_target          = &target;
    auto body                = runtime_value(description.definition, env, result);
    if (!body)
        return body.error();

    if (ctx.type_of_value(body->id) != result && ctx.type_of_value(body->id) != Compctx::never_type)
        return Diag{DiagId::invalid_operation, body->span, "fn result type mismatch"};

    ctx.complete_fn(id, *body, target.used ? std::optional{target.id} : std::nullopt);
    return std::monostate{};
}

Result<CompentRef> Elaborator::call_fn(const parser::Call& form,
                                       const semantic::Scope& env, Span span) {
    auto callee = use(form.callee, env);
    if (!callee)
        return callee.error();
    const auto& target = ctx[callee->id];
    if (std::holds_alternative<EnumVariant>(target))
        return construct_variant(callee->id, form, env, span);
    if (std::holds_alternative<Form>(target))
        return Diag{DiagId::invalid_operation, span, "form application requires '<...>'"};
    auto fn = std::get_if<Fn>(&target);
    if (!fn)
        return Diag{DiagId::invalid_operation, span, "expected callable fn"};
    auto signature = std::get<FnType>(ctx[fn->signature]);
    auto builtin   = fn->builtin;
    if (signature.parameters.size() != form.arguments.size())
        return Diag{DiagId::invalid_operation, span, "wrong argument count"};
    FnCall invocation{callee->id, {}};
    for (auto argument : form.arguments) {
        auto value =
            runtime_value(argument, env, signature.parameters[invocation.arguments.size()]);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) != signature.parameters[invocation.arguments.size()])
            return Diag{DiagId::invalid_operation, value->span, "argument type mismatch"};
        invocation.arguments.push_back(*value);
    }
    if (builtin == BuiltinFn::assert_)
        return ctx.add(Expr{Compctx::unit, Assert{invocation.arguments.front()}});
    if (auto status = complete_fn(invocation.fn); !status)
        return status.error();
    return ctx.add(Expr{signature.result, std::move(invocation)});
}
} // namespace islang
