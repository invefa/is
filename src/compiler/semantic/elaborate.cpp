#include "elaborator.hpp"
#include "eval.hpp"
#include <charconv>

namespace islang {
Result<EntRef> Elaborator::use(parser::ParsentRef ref, const semantic::Scope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    return EntRef{*id, parsent[ref].span};
}

Result<EntRef> Elaborator::integer_operand(parser::ParsentRef ref, const semantic::Scope& env) {
    auto operand = use(ref, env);
    if (!operand)
        return operand.error();
    if (ctx.value_type((*operand).id) != ValueType::i32)
        return Diag{DiagId::invalid_operation, parsent[ref].span, "expected i32 operand"};
    return as_value(*operand);
}

EntRef Elaborator::as_value(EntRef use) {
    // Binding preserves the region identity. Only a value use requests a read.
    if (auto region = std::get_if<Region>(&ctx[use.id]))
        use.id = ctx.add(Expr{region->type, Read{use.id}});
    return use;
}

Result<CompentRef> Elaborator::elaborate_type(parser::ParsentRef ref, const semantic::Scope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    if (auto proto = std::get_if<FnProto>(&ctx[*id]))
        return proto->signature;
    if (!ctx.is_type(*id))
        return Diag{DiagId::expected_type, parsent[ref].span, "expected type"};
    return id;
}

Result<CompentRef> Elaborator::elaborate_compent(parser::ParsentRef ref, const semantic::Scope& env,
                                                 Access access, bool* constructed_region) {
    const auto& node = parsent[ref];
    if (auto literal = std::get_if<parser::Literal>(&node.as)) {
        if (auto truth = std::get_if<bool>(&literal->value))
            return Compctx::boolean(*truth);
        const auto&  text = std::get<std::string>(literal->value);
        std::int32_t value{};
        auto         parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            return Diag{DiagId::invalid_literal, node.span, "invalid i32 literal"};
        return ctx.integer(value);
    }
    if (auto name = std::get_if<parser::Path>(&node.as)) {
        auto target = path(*name, env);
        if (!target)
            return target.error();
        auto resolved = resolve_name(*target, node.span);
        if (!resolved)
            return resolved.error();
        if (access == Access::normal && std::holds_alternative<ConstScope>(ctx[*resolved]))
            return evaluate_constscope(*resolved, node.span);
        return resolved;
    }
    if (auto retain = std::get_if<parser::Retain>(&node.as)) {
        auto inner = retain->operand;
        while (auto group = std::get_if<parser::Group>(&parsent[inner].as)) {
            if (!group->inner)
                break;
            inner = *group->inner;
        }
        auto name = std::get_if<parser::Path>(&parsent[inner].as);
        if (!retain->resolve && name && name->names.size() == 1) {
            const auto& spelling = name->names.front().text;
            return ctx.add(Name{spelling, env.resolve(spelling)});
        }
        if (retain->resolve && !name)
            return Diag{DiagId::invalid_operation, node.span, "expected a name after @:"};
        return elaborate_compent(inner, env, Access::raw);
    }
    if (auto group = std::get_if<parser::Group>(&node.as)) {
        if (group->inner)
            return elaborate_compent(*group->inner, env, access, constructed_region);
        return Compctx::unit;
    }
    if (auto fn = std::get_if<parser::Fn>(&node.as))
        return elaborate_fn(*fn, env, node.span);
    if (auto call = std::get_if<parser::FnCall>(&node.as))
        return call_fn(*call, env, node.span);
    if (auto tuple = std::get_if<parser::Tuple>(&node.as))
        return elaborate_tuple(*tuple, env);
    if (auto nominal = std::get_if<parser::Type>(&node.as)) {
        auto id = elaborate_type(nominal->type, env);
        if (!id)
            return id.error();
        return ctx.add(Type{*id});
    }
    if (auto suffix = std::get_if<parser::Subscript>(&node.as))
        return elaborate_array(*suffix, env);
    if (auto branch = std::get_if<parser::Conditional>(&node.as))
        return conditional(*branch, env, node.span);
    if (auto binary = std::get_if<parser::Binary>(&node.as))
        return binary_expression(*binary, env);
    if (auto let = std::get_if<parser::Let>(&node.as))
        return region(*let, env, node.span, constructed_region);
    if (auto op = std::get_if<parser::LogicalNot>(&node.as))
        return logical_not(*op, env, node.span);
    if (auto constant = std::get_if<parser::ConstExpr>(&node.as)) {
        auto operand = runtime_value(constant->operand, env);
        if (!operand)
            return operand.error();
        return evaluate(*operand, ctx);
    }
    if (auto solve = std::get_if<parser::Solve>(&node.as)) {
        auto target = elaborate_compent(solve->operand, env, Access::raw);
        if (!target)
            return target.error();
        // Solving a name ends at the denoted compent, even if it is a constscope.
        if (std::holds_alternative<Name>(ctx[*target]))
            return resolve_name(*target, node.span);
        if (std::holds_alternative<ConstScope>(ctx[*target]))
            return evaluate_constscope(*target, node.span);
        return evaluate({*target, node.span}, ctx);
    }
    semantic::Scope local{&env};
    if (auto def = std::get_if<parser::Space>(&node.as))
        return space(def->body, local, node.span);
    if (std::holds_alternative<parser::ConstScope>(node.as)) {
        Bindings captures;
        for (auto current = &env; current; current = current->parent)
            captures.insert(captures.end(), current->bindings.begin(), current->bindings.end());
        auto id = ctx.add(ConstScope{source, ref, std::move(captures), {}, false});
        return access == Access::raw ? Result<CompentRef>{id} : evaluate_constscope(id, node.span);
    }
    if (auto block = std::get_if<parser::Scope>(&node.as)) {
        auto scope = body(*block, local);
        if (!scope)
            return scope.error();
        return ctx.add(Scope{std::move(scope).value()});
    }
    const auto& block = std::get<parser::Struct>(node.as).body;
    Struct      structure;
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl)
            return invalid_struct_statement(node.span);
        auto effect = declaration(*decl, local, Admission::constructed_here);
        if (!effect)
            return effect.error();
        if (*effect) {
            auto        id     = (**effect).id;
            const auto& region = std::get<Region>(ctx[id]);
            if (region.initial && !std::holds_alternative<Literal>(ctx[region.initial->id]))
                return Diag{DiagId::invalid_initializer, region.initial->span,
                            "only scalar constant field initializers are supported"};
            structure.fields.push_back(id);
        }
    }
    if (block.tail)
        return invalid_struct_statement(parsent[*block.tail].span);
    structure.members = std::move(local.bindings);
    return ctx.intern_struct(std::move(structure));
}

Result<SemTree> Elaborator::body(const parser::Scope& block, semantic::Scope& env) {
    SemTree scope;
    for (const auto& item : block.statements) {
        if (auto decl = std::get_if<parser::Declaration>(&item)) {
            auto effect = declaration(*decl, env);
            if (!effect)
                return effect.error();
            if (*effect)
                scope.statements.emplace_back(Declare{**effect});
        } else if (auto include = std::get_if<parser::Import>(&item)) {
            if (auto status = import(*include, env); !status)
                return status.error();
        } else if (auto assign = std::get_if<parser::Assignment>(&item)) {
            auto lhs = use(assign->lhs, env);
            if (!lhs)
                return lhs.error();
            if (!std::holds_alternative<Region>(ctx[(*lhs).id]))
                return Diag{DiagId::invalid_operation, (*lhs).span, "assignment requires a region"};
            auto rhs = runtime_value(assign->rhs, env);
            if (!rhs)
                return rhs.error();
            if (ctx.value_type(lhs->id) != ctx.value_type(rhs->id))
                return Diag{DiagId::invalid_operation, rhs->span, "assignment type mismatch"};
            scope.statements.emplace_back(Assign{*lhs, *rhs});
        } else {
            auto operand = runtime_value(std::get<parser::DoStmt>(item).value, env);
            if (!operand)
                return operand.error();
            scope.statements.emplace_back(DoStmt{*operand});
        }
    }
    if (block.tail) {
        auto tail = runtime_value(*block.tail, env);
        if (!tail)
            return tail.error();
        scope.tail = *tail;
    }
    return scope;
}

Result<EntRef> Elaborator::runtime_value(parser::ParsentRef ref, const semantic::Scope& env) {
    auto value = use(ref, env);
    if (!value)
        return value.error();
    if (ctx.value_type((*value).id) == ValueType::unavailable)
        return Diag{DiagId::invalid_operation, parsent[ref].span, "expected runtime value"};
    return as_value(*value);
}

Result<Module> elaborate(const parser::Parsent& parsent) {
    Module          module;
    semantic::Scope builtins{nullptr, {{"i32", Compctx::i32_type}, {"bool", Compctx::bool_type}}};
    semantic::Scope root{&builtins};
    auto            source = std::make_shared<const parser::Parsent>(parsent);
    auto            entry  = Elaborator(source, module.ctx).body(source->root, root);
    if (!entry)
        return entry.error();
    module.entry    = std::move(entry).value();
    module.bindings = std::move(root.bindings);
    return module;
}
} // namespace islang
