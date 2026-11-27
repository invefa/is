#include "elaborator.hpp"
#include "eval.hpp"
#include <charconv>

namespace islang {
Result<ValueUse> Elaborator::use(syntax::Ref ref, const Environment& env) {
    auto id = entity(ref, env);
    if (!id)
        return id.error();
    return ValueUse{*id, tree[ref].span};
}

Result<ValueUse> Elaborator::integer_operand(syntax::Ref ref, const Environment& env) {
    auto operand = use(ref, env);
    if (!operand)
        return operand.error();
    if (entities.value_kind((*operand).id) != ValueKind::i32)
        return Diagnostic{DiagnosticCode::invalid_operation, tree[ref].span,
                          "expected i32 operand"};
    return as_value(*operand);
}

ValueUse Elaborator::as_value(ValueUse use) {
    // Binding preserves the region identity. Only a value use requests a read.
    if (std::holds_alternative<Region>(entities[use.id]))
        use.id = entities.add(Read{use.id});
    return use;
}

Result<EntityId> Elaborator::type_of_form(syntax::Ref ref, const Environment& env) {
    auto id = entity(ref, env);
    if (!id)
        return id.error();
    if (auto proto = std::get_if<Prototype>(&entities[*id]))
        return proto->signature;
    if (!entities.is_type(*id))
        return Diagnostic{DiagnosticCode::expected_type, tree[ref].span, "expected type"};
    return id;
}

Result<EntityId> Elaborator::entity(syntax::Ref ref, const Environment& env, Access access,
                                    bool* constructed_region) {
    const auto& node = tree[ref];
    if (auto number = std::get_if<syntax::Number>(&node.form)) {
        auto&        text = number->spelling;
        std::int32_t value{};
        auto         parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            return Diagnostic{DiagnosticCode::invalid_literal, node.span, "invalid i32 literal"};
        return entities.integer(value);
    }
    if (auto name = std::get_if<syntax::Path>(&node.form)) {
        auto target = path(*name, env);
        if (!target)
            return target.error();
        auto resolved = resolve_name(*target, node.span);
        if (!resolved)
            return resolved.error();
        if (access == Access::normal && std::holds_alternative<ConstScope>(entities[*resolved]))
            return force(*resolved, node.span);
        return resolved;
    }
    if (auto retain = std::get_if<syntax::Retain>(&node.form)) {
        auto inner = retain->operand;
        while (auto group = std::get_if<syntax::Group>(&tree[inner].form)) {
            if (!group->inner)
                break;
            inner = *group->inner;
        }
        auto name = std::get_if<syntax::Path>(&tree[inner].form);
        if (!retain->resolve && name && name->names.size() == 1) {
            const auto& spelling = name->names.front().text;
            return entities.add(NameEntity{spelling, env.resolve(spelling)});
        }
        if (retain->resolve && !name)
            return Diagnostic{DiagnosticCode::invalid_operation, node.span,
                              "expected a name after @:"};
        return entity(inner, env, Access::raw);
    }
    if (auto group = std::get_if<syntax::Group>(&node.form)) {
        if (group->inner)
            return entity(*group->inner, env, access, constructed_region);
        return Entities::unit;
    }
    if (auto fn = std::get_if<syntax::Function>(&node.form))
        return function(*fn, env, node.span);
    if (auto call = std::get_if<syntax::Call>(&node.form))
        return call_function(*call, env, node.span);
    if (auto tuple = std::get_if<syntax::Tuple>(&node.form))
        return tuple_type(*tuple, env);
    if (auto nominal = std::get_if<syntax::Nominal>(&node.form)) {
        auto id = type_of_form(nominal->type, env);
        if (!id)
            return id.error();
        return entities.add(NominalType{*id});
    }
    if (auto suffix = std::get_if<syntax::Subscript>(&node.form))
        return array_type(*suffix, env);
    if (auto branch = std::get_if<syntax::Conditional>(&node.form))
        return conditional(*branch, env, node.span);
    if (auto binary = std::get_if<syntax::Binary>(&node.form))
        return binary_expression(*binary, env);
    if (auto let = std::get_if<syntax::Let>(&node.form))
        return region(*let, env, node.span, constructed_region);
    if (auto solve = std::get_if<syntax::Solve>(&node.form)) {
        auto target = entity(solve->operand, env, Access::raw);
        if (!target)
            return target.error();
        if (std::holds_alternative<ConstScope>(entities[*target]))
            return force(*target, node.span);
        return evaluate({*target, node.span}, entities);
    }
    Environment local{&env};
    if (auto def = std::get_if<syntax::Space>(&node.form))
        return space(def->body, local, node.span);
    if (std::holds_alternative<syntax::ConstBlock>(node.form)) {
        Bindings captures;
        for (auto current = &env; current; current = current->parent)
            captures.insert(captures.end(), current->bindings.begin(), current->bindings.end());
        auto id = entities.add(ConstScope{source, ref, std::move(captures), {}, false});
        return access == Access::raw ? Result<EntityId>{id} : force(id, node.span);
    }
    if (auto block = std::get_if<syntax::Block>(&node.form)) {
        auto scope = body(*block, local);
        if (!scope)
            return scope.error();
        return entities.add(std::move(scope).value());
    }
    const auto& block = std::get<syntax::Struct>(node.form).body;
    Structure   structure;
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<syntax::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        auto decl = std::get_if<syntax::Declaration>(&item);
        if (!decl)
            return unsupported_member(node.span);
        auto effect = declaration(*decl, local, Admission::constructed_here);
        if (!effect)
            return effect.error();
        if (*effect) {
            auto        id     = (**effect).id;
            const auto& region = std::get<Region>(entities[id]);
            if (region.initial &&
                !std::holds_alternative<std::int32_t>(entities[region.initial->id]) &&
                !std::holds_alternative<bool>(entities[region.initial->id]))
                return Diagnostic{DiagnosticCode::invalid_initializer, region.initial->span,
                                  "only scalar constant field initializers are supported"};
            structure.fields.push_back(id);
        }
    }
    if (block.tail)
        return unsupported_member(tree[*block.tail].span);
    structure.members = std::move(local.bindings);
    return entities.structure(std::move(structure));
}

Result<Scope> Elaborator::body(const syntax::Block& block, Environment& env) {
    Scope scope;
    for (const auto& item : block.statements) {
        if (auto decl = std::get_if<syntax::Declaration>(&item)) {
            auto effect = declaration(*decl, env);
            if (!effect)
                return effect.error();
            if (*effect)
                scope.statements.emplace_back(Declare{**effect});
        } else if (auto include = std::get_if<syntax::Import>(&item)) {
            if (auto status = import(*include, env); !status)
                return status.error();
        } else if (auto assign = std::get_if<syntax::Assignment>(&item)) {
            auto lhs = use(assign->lhs, env);
            if (!lhs)
                return lhs.error();
            if (!std::holds_alternative<Region>(entities[(*lhs).id]))
                return Diagnostic{DiagnosticCode::invalid_operation, (*lhs).span,
                                  "assignment requires a region"};
            auto rhs = runtime_value(assign->rhs, env);
            if (!rhs)
                return rhs.error();
            if (entities.value_kind(lhs->id) != entities.value_kind(rhs->id))
                return Diagnostic{DiagnosticCode::invalid_operation, rhs->span,
                                  "assignment type mismatch"};
            scope.statements.emplace_back(Assign{*lhs, *rhs});
        } else {
            auto operand = runtime_value(std::get<syntax::ExpressionStatement>(item).value, env);
            if (!operand)
                return operand.error();
            scope.statements.emplace_back(Evaluate{*operand});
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

Result<ValueUse> Elaborator::runtime_value(syntax::Ref ref, const Environment& env) {
    auto value = use(ref, env);
    if (!value)
        return value.error();
    if (entities.value_kind((*value).id) == ValueKind::unavailable)
        return Diagnostic{DiagnosticCode::invalid_operation, tree[ref].span,
                          "expected runtime value"};
    return as_value(*value);
}

Result<Module> elaborate(const syntax::Tree& tree) {
    Module      module;
    Environment builtins{nullptr,
                         {{"i32", Entities::i32_type},
                          {"bool", Entities::bool_type},
                          {"true", Entities::boolean(true)},
                          {"false", Entities::boolean(false)}}};
    Environment root{&builtins};
    auto        source = std::make_shared<const syntax::Tree>(tree);
    auto        entry  = Elaborator(source, module.entities).body(source->root, root);
    if (!entry)
        return entry.error();
    module.entry    = std::move(entry).value();
    module.bindings = std::move(root.bindings);
    return module;
}
} // namespace islang
