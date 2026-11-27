#include "elaborator.hpp"

namespace islang {
Result<EntityId> Elaborator::function(const syntax::Function& form, const Environment& env,
                                      SourceSpan span) {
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
    auto body = runtime_value(*form.body, local);
    if (!body)
        return body.error();
    auto kind = entities.value_kind((*body).id);
    if (Entities::kind_of_type(*result) != kind)
        return Diagnostic{DiagnosticCode::invalid_operation, (*body).span,
                          "function result type mismatch"};
    return entities.add(Function{type, std::move(parameters), *body});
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
    return entities.add(std::move(invocation));
}
} // namespace islang
