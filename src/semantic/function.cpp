#include "elaborator.hpp"

namespace islang {
Result<EntityId> Elaborator::function(const syntax::Function& form, const Environment& env,
                                      SourceSpan span, bool defer_body) {
    FunctionType             signature{};
    std::vector<std::string> names;
    std::vector<EntityId>    parameters;
    Environment              local{&env};
    bool                     named = false;
    for (const auto& parameter : form.parameters) {
        auto type = type_of_form(parameter.type, env);
        if (!type)
            return type.error();
        signature.parameters.push_back(*type);
        if (form.body && *type != Entities::i32_type && *type != Entities::bool_type)
            return Diagnostic{DiagnosticCode::invalid_operation, span,
                              "function execution requires scalar parameters"};
        named |= parameter.name.has_value();
        names.push_back(parameter.name ? parameter.name->text : "");
        auto slot = entities.add(Region{*type, false, {}});
        owned.insert(slot);
        parameters.push_back(slot);
        if (parameter.name && parameter.name->text != "_") {
            if (lookup(local.bindings, parameter.name->text))
                return Diagnostic{DiagnosticCode::duplicate_binding, parameter.name->span,
                                  "duplicate parameter"};
            local.bindings.emplace_back(parameter.name->text, slot);
        }
    }
    auto result = type_of_form(form.result, env);
    if (!result)
        return result.error();
    signature.result = *result;
    auto type        = entities.intern_type(std::move(signature));
    if (!form.body)
        return named ? entities.add(Prototype{type, std::move(names)}) : type;
    auto         id = entities.add(Function{type, std::move(parameters), {}});
    FunctionBody body{*form.body, std::move(local)};
    if (defer_body) {
        // The surrounding space can resolve aliases as soon as it has the signature.
        pending_functions.emplace(id, std::move(body));
    } else if (auto status = elaborate_function_body(id, body); !status) {
        return status.error();
    }
    return id;
}

Status Elaborator::complete_function(EntityId id) {
    auto pending = pending_functions.extract(id);
    if (pending.empty())
        return std::monostate{};

    // Reentry can reference the signature while this body is being elaborated.
    return elaborate_function_body(id, pending.mapped());
}

Status Elaborator::elaborate_function_body(EntityId id, const FunctionBody& description) {
    auto body = runtime_value(description.definition, description.environment);
    if (!body)
        return body.error();

    auto signature = std::get<Function>(entities[id]).signature;
    auto result    = std::get<FunctionType>(entities[signature]).result;
    if (Entities::kind_of_type(result) != entities.value_kind(body->id))
        return Diagnostic{DiagnosticCode::invalid_operation, body->span,
                          "function result type mismatch"};

    entities.complete_function(id, *body);
    return std::monostate{};
}

Result<EntityId> Elaborator::call_function(const syntax::Call& form, const Environment& env,
                                           SourceSpan span) {
    auto callee = use(form.callee, env);
    if (!callee)
        return callee.error();
    auto fn = std::get_if<Function>(&entities[(*callee).id]);
    if (!fn)
        return Diagnostic{DiagnosticCode::invalid_operation, span, "expected callable function"};
    auto signature = std::get<FunctionType>(entities[fn->signature]);
    if (signature.parameters.size() != form.arguments.size())
        return Diagnostic{DiagnosticCode::invalid_operation, span, "wrong argument count"};
    Call invocation{(*callee).id, {}};
    for (auto argument : form.arguments) {
        auto value = runtime_value(argument, env);
        if (!value)
            return value.error();
        if (entities.value_kind(value->id) !=
            Entities::kind_of_type(signature.parameters[invocation.arguments.size()]))
            return Diagnostic{DiagnosticCode::invalid_operation, value->span,
                              "argument type mismatch"};
        invocation.arguments.push_back(*value);
    }
    if (auto status = complete_function(invocation.function); !status)
        return status.error();
    return entities.add(std::move(invocation));
}
} // namespace islang
