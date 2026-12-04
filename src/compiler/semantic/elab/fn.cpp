#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::elaborate_fn(const parser::Fn& declaration_syntax, const semantic::LexicalScope& env,
                                            Span span, bool defer_body) {
    FnType                   signature{};
    std::vector<std::string> names;
    std::vector<std::optional<Span>> declarations;
    std::vector<CompentRef>  parameters;
    semantic::LexicalScope          local{&env};
    bool                     named = false;
    using parser::ParameterTail;
    for (const auto& parameter : declaration_syntax.parameters) {
        signature.tail = parameter.tail;
        if (parameter.tail == ParameterTail::rest)
            break;
        auto type = elaborate_type(parameter.type, env);
        if (!type)
            return type.error();
        signature.parameters.push_back(*type);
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
            signature.result = *result;
        } else {
            return Diag{DiagId::expected_type, parsent[*declaration_syntax.result].span, "expected type"};
        }
    }
    auto type = ctx.intern_type(std::move(signature));
    if (!declaration_syntax.body) {
        auto id = named || result_proto
            ? ctx.add(FnProto{type, std::move(names), std::move(declarations), result_proto})
            : type;
        record(span, id, OccurrenceRole::definition);
        return id;
    }
    auto   id = ctx.add(Fn{type, std::move(parameters), {}, {}, {}, std::move(names)});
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
    const auto signature = std::get<FnType>(ctx[description.signature]);
    semantic::LexicalScope local{&env};
    std::vector<CompentRef> parameters;
    for (std::size_t i = 0; i < signature.parameters.size(); ++i) {
        auto type = signature.parameters[i];
        if (!is_stored_value(isvm::type_representation(type, ctx)))
            return Diag{DiagId::invalid_operation, span, "fn parameter type has no runtime storage"};
        const auto storage = signature.tail == parser::ParameterTail::repeat && i + 1 == signature.parameters.size()
            ? ctx.intern_type(Slice{type}) : type;
        auto slot = ctx.add(Region{storage, RegionAccess::immutable, {}});
        adopt_region(slot);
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
    env.exit_target = &target;
    env.references.definition_boundary = true;
    auto elaborate_body = [&](const parser::Scope& syntax) -> Result<EntRef> {
        semantic::LexicalScope local{&env};
        auto scope = this->body(syntax, local, nullptr, expected);
        if (!scope)
            return scope.error();
        auto result = ctx.add(Scope{std::move(scope).value()});
        if (expected && std::holds_alternative<Sum>(ctx[*expected]))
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

Result<CompentRef> Elaborator::call_fn(const parser::Call& syntax,
                                       const semantic::LexicalScope& env, Span span) {
    auto callee = resolve_compent(syntax.callee, env);
    if (!callee)
        return callee.error();
    const auto& target = ctx[callee->id];
    if (auto signature = std::get_if<FnType>(&target)) {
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
    auto callable = type ? std::get_if<FnType>(&ctx[*type]) : nullptr;
    if (!callable)
        return Diag{DiagId::invalid_operation, callee->span,
                    "expected callable fn, found " + ctx.describe_compent(callee->id)};
    auto signature = *callable;
    auto builtin = fn ? fn->builtin : std::nullopt;
    const bool direct = fn != nullptr;
    using parser::ParameterTail;
    const bool repeated = signature.tail == ParameterTail::repeat;
    const auto fixed = signature.parameters.size() - (repeated ? 1 : 0);
    if (signature.tail == ParameterTail::rest)
        return Diag{DiagId::invalid_operation, span, "unconstrained variadic fn calls have no defined calling convention"};
    const bool splice = std::ranges::any_of(syntax.arguments, [&](auto argument) {
        return std::holds_alternative<parser::Solve>(parsent[argument].as);
    });
    auto count_error = [&](std::size_t count) {
        return Diag{DiagId::invalid_operation, span, "wrong argument count: expected " +
                    (repeated ? std::string("at least ") : std::string{}) + std::to_string(fixed) + ", found " + std::to_string(count)};
    };
    if (!splice && (syntax.arguments.size() < fixed || (!repeated && syntax.arguments.size() != fixed)))
        return count_error(syntax.arguments.size());
    SemTree program;
    FnCall invocation{read_value(*callee), {}};
    std::vector<EntRef> tail;
    auto append = [&](EntRef value) -> Status {
        const auto position = invocation.arguments.size();
        if (!repeated && position >= fixed)
            return count_error(position + 1);
        const auto expected = signature.parameters[position];
        if (const auto actual = ctx.type_of_value(value.id); actual != expected)
            return type_mismatch(value.span,
                "argument type mismatch for argument " + std::to_string(position + tail.size() + 1),
                expected, actual.value_or(Compctx::never_type));
        auto& arguments = position < fixed ? invocation.arguments : tail;
        arguments.push_back(program.statements.empty() ? read_value(value) : stage_value(value, program));
        return std::monostate{};
    };
    for (auto argument : syntax.arguments) {
        SemTree preparation;
        auto expanded = expand_tuple(argument, env, preparation);
        if (!expanded)
            return expanded.error();
        if (*expanded) {
            if (!preparation.statements.empty()) {
                if (program.statements.empty()) {
                    if (!builtin)
                        invocation.callee = stage_value(invocation.callee, program);
                    for (auto& part : invocation.arguments)
                        part = stage_value(part, program);
                    for (auto& part : tail)
                        part = stage_value(part, program);
                }
                program.statements.insert(program.statements.end(),
                    preparation.statements.begin(), preparation.statements.end());
            }
            for (auto part : (**expanded).parts)
                if (auto status = append(part); !status)
                    return status.error();
            continue;
        }
        const auto position = invocation.arguments.size();
        if (!repeated && position >= fixed)
            return count_error(position + 1);
        auto value = runtime_value(argument, env, signature.parameters[position]);
        if (!value)
            return value.error();
        if (auto status = append(*value); !status)
            return status.error();
    }
    if (invocation.arguments.size() != fixed)
        return count_error(invocation.arguments.size());
    if (repeated) {
        const auto element = signature.parameters.back();
        const auto array_type = ctx.intern_type(Array{element, static_cast<std::int64_t>(tail.size())});
        const auto array = ctx.add(ArrayInit{array_type, std::move(tail)});
        const auto slice = ctx.intern_type(Slice{element});
        const auto view = ctx.add(Expr{slice, SliceRange{{array, span}, {}, {}}});
        invocation.arguments.push_back({view, span});
    }
    if (direct) {
        if (auto status = complete_fn(callee->id); !status)
            return status.error();
    }
    auto result = builtin == BuiltinFn::assert_
        ? ctx.add(Expr{Compctx::unit, Assert{invocation.arguments.front()}})
        : ctx.add(Expr{signature.result, std::move(invocation)});
    if (program.statements.empty())
        return result;
    program.tail = EntRef{result, span};
    program.result = signature.result;
    return ctx.add(Scope{std::move(program)});
}
} // namespace islang
