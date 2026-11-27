#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::function(const parser::Fn& form, const semantic::Scope& env,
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
        if (form.body && *type != Compctx::i32_type && *type != Compctx::bool_type)
            return Diag{DiagId::invalid_operation, span,
                        "function execution requires scalar parameters"};
        named |= parameter.name.has_value();
        names.push_back(parameter.name ? parameter.name->text : "");
        auto slot = ctx.add(Region{*type, false, {}});
        owned.insert(slot);
        parameters.push_back(slot);
        if (parameter.name && parameter.name->text != "_") {
            if (lookup(local.bindings, parameter.name->text))
                return Diag{DiagId::duplicate_binding, parameter.name->span, "duplicate parameter"};
            local.bindings.emplace_back(parameter.name->text, slot);
        }
    }
    auto result = elaborate_type(form.result, env);
    if (!result)
        return result.error();
    signature.result = *result;
    auto type        = ctx.intern_type(std::move(signature));
    if (!form.body)
        return named ? ctx.add(FnProto{type, std::move(names)}) : type;
    auto         id = ctx.add(Fn{type, std::move(parameters), {}});
    FunctionBody body{*form.body, std::move(local)};
    if (defer_body) {
        // The surrounding space can resolve aliases as soon as it has the signature.
        pending_functions.emplace(id, std::move(body));
    } else if (auto status = elaborate_function_body(id, body); !status) {
        return status.error();
    }
    return id;
}

Status Elaborator::complete_function(CompentRef id) {
    auto pending = pending_functions.extract(id);
    if (pending.empty())
        return std::monostate{};

    // Reentry can reference the signature while this body is being elaborated.
    return elaborate_function_body(id, pending.mapped());
}

Status Elaborator::elaborate_function_body(CompentRef id, const FunctionBody& description) {
    auto body = runtime_value(description.definition, description.environment);
    if (!body)
        return body.error();

    auto signature = std::get<Fn>(ctx[id]).signature;
    auto result    = std::get<FnType>(ctx[signature]).result;
    if (Compctx::value_type_of(result) != ctx.value_type(body->id))
        return Diag{DiagId::invalid_operation, body->span, "function result type mismatch"};

    ctx.complete_function(id, *body);
    return std::monostate{};
}

Result<CompentRef> Elaborator::call_function(const parser::FnCall& form, const semantic::Scope& env,
                                             Span span) {
    auto callee = use(form.callee, env);
    if (!callee)
        return callee.error();
    auto fn = std::get_if<Fn>(&ctx[(*callee).id]);
    if (!fn)
        return Diag{DiagId::invalid_operation, span, "expected callable function"};
    auto signature = std::get<FnType>(ctx[fn->signature]);
    if (signature.parameters.size() != form.arguments.size())
        return Diag{DiagId::invalid_operation, span, "wrong argument count"};
    FnCall invocation{(*callee).id, {}};
    for (auto argument : form.arguments) {
        auto value = runtime_value(argument, env);
        if (!value)
            return value.error();
        if (ctx.value_type(value->id) !=
            Compctx::value_type_of(signature.parameters[invocation.arguments.size()]))
            return Diag{DiagId::invalid_operation, value->span, "argument type mismatch"};
        invocation.arguments.push_back(*value);
    }
    if (auto status = complete_function(invocation.function); !status)
        return status.error();
    return ctx.add(std::move(invocation));
}
} // namespace islang
