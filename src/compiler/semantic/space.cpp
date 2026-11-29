#include "elaborator.hpp"
#include "eval.hpp"

namespace islang {
Result<CompentRef> Elaborator::space(const parser::Scope& block, semantic::Scope& local,
                                     Span span, bool file_scope) {
    if (block.tail)
        return Diag{DiagId::invalid_operation, parsent[*block.tail].span,
                    "space has no tail result"};
    std::vector<const parser::Declaration*> declarations;
    for (const auto& item : block.statements) {
        if (file_scope && std::holds_alternative<parser::Import>(item))
            continue;
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl || !decl->label) {
            if (file_scope) {
                auto ref = decl ? decl->target : std::holds_alternative<parser::Assignment>(item)
                    ? std::get<parser::Assignment>(item).lhs : std::get<parser::DoStmt>(item).value;
                return Diag{DiagId::invalid_module, parsent[ref].span,
                            "expected a declaration or import in a module"};
            }
            return Diag{DiagId::invalid_operation, span, "expected named space member"};
        }
        const auto& name = *decl->label;
        if (lookup(local.bindings, name.text))
            return Diag{DiagId::duplicate_binding, name.span,
                        "duplicate binding '" + name.text + "'"};
        auto slot = ctx.add(Name{name.text, {}});
        local.bindings.emplace_back(name.text, slot);
        declarations.push_back(decl);
    }
    for (std::size_t i = 0; i < declarations.size(); ++i) {
        auto slot = local.bindings[i].second;
        pending.emplace(slot, Pending{declarations[i]->target, &local, false, file_scope});
    }

    auto complete_space = [&]() -> Result<CompentRef> {
        for (const auto& item : block.statements) {
            if (auto include = std::get_if<parser::Import>(&item)) {
                if (auto status = import(*include, local); !status)
                    return status.error();
            }
        }
        Space result;
        for (std::size_t i = 0; i < declarations.size(); ++i) {
            const auto& decl = *declarations[i];
            auto slot = local.bindings[i].second;
            auto id = complete_binding(slot, decl.label->span);
            if (!id)
                return id.error();
            record(decl.label->span, *id, OccurrenceRole::binding);
            if (decl.exported)
                result.exports.emplace_back(decl.label->text, *id);
        }
        // Finish unused fns too, while the space environment is still available.
        for (std::size_t i = 0; i < declarations.size(); ++i) {
            auto target = std::get<Name>(ctx[local.bindings[i].second]).target;
            if (auto status = complete_fn(*target); !status)
                return status.error();
        }
        return ctx.add(std::move(result));
    };
    auto result = complete_space();
    if (!result) {
        for (std::size_t i = 0; i < declarations.size(); ++i)
            pending.erase(local.bindings[i].second);
    }
    return result;
}

Result<CompentRef> Elaborator::complete_binding(CompentRef slot, Span where) {
    auto       item   = pending.find(slot);
    const auto target = std::get<Name>(ctx[slot]).target;
    if (target)
        return *target;
    if (item == pending.end() || item->second.active)
        return Diag{DiagId::invalid_operation, where, "cyclic space binding"};

    item->second.active    = true;
    auto        definition = item->second.definition;
    const auto& env        = *item->second.environment;
    const auto* node       = &parsent[definition];
    while (auto group = std::get_if<parser::Group>(&node->as)) {
        if (!group->inner)
            break;
        node = &parsent[*group->inner];
    }

    auto fn = std::get_if<parser::Fn>(&node->as);
    bool constructed_region = false;
    auto value = fn ? elaborate_fn(*fn, env, node->span, true)
                    : elaborate_compent(definition, env, Access::normal, &constructed_region);
    if (!value)
        return value.error();
    if (item->second.file_scope && constructed_region && std::holds_alternative<Region>(ctx[*value])) {
        auto initial = std::get<Region>(ctx[*value]).initial;
        if (!initial || !is_scalar(ctx.value_type(initial->id)))
            return Diag{DiagId::invalid_initializer, node->span,
                        "module region requires a scalar constant initializer"};
        auto constant = evaluate(*initial, ctx);
        if (!constant)
            return constant.error();
        ctx.set_region_initial(*value, EntRef{*constant, initial->span});
        ctx.set_static(*value);
        owned.insert(*value);
    }
    ctx.bind_name(slot, *value);
    pending.erase(item);
    return *value;
}

Result<CompentRef> Elaborator::elaborate_path(const parser::Path& path, const semantic::Scope& env,
                                              std::optional<CompentRef> inferred_type) {
    const auto* base_name = std::get_if<parser::Name>(&parsent[path.base].as);
    auto        base      = inferred_type && base_name && base_name->text == "_"
                                ? Result<CompentRef>{*inferred_type}
                                : elaborate_compent(path.base, env);
    if (!base)
        return base.error();

    auto current = *base;
    for (std::size_t i = 0; i < path.names.size(); ++i) {
        const auto& name   = path.names[i];
        auto        target = lookup_member(current, name.text);
        if (!target)
            return Diag{DiagId::unknown_member, name.span, "unknown member '" + name.text + "'"};
        if (i + 1 == path.names.size()) {
            record(name.span, *target, OccurrenceRole::reference);
            return *target;
        }
        auto resolved = interpret(*target, name.span, Access::normal);
        if (!resolved)
            return resolved.error();
        current = *resolved;
        record(name.span, current, OccurrenceRole::reference);
    }
    return current;
}

Result<CompentRef> Elaborator::interpret(CompentRef id, Span span, Access access,
                                         std::optional<OccurrenceRole> role) {
    auto resolved = resolve_name(id, span);
    if (!resolved)
        return resolved.error();
    if (role)
        record(span, *resolved, *role);
    if (access == Access::normal && std::holds_alternative<ConstScope>(ctx[*resolved]))
        return evaluate_constscope(*resolved, span);
    return resolved;
}

std::optional<CompentRef> Elaborator::lookup_member(CompentRef       parent,
                                                    std::string_view name) const {
    const auto& compent = ctx[parent];
    if (auto structure = std::get_if<Struct>(&compent))
        return lookup(structure->members, name);
    if (auto union_type = std::get_if<Union>(&compent))
        return lookup(union_type->members, name);
    if (auto enum_type = std::get_if<Enum>(&compent))
        return lookup(enum_type->variants, name);
    if (auto tuple = std::get_if<Tuple>(&compent))
        return lookup(tuple->members, name);
    if (auto space = std::get_if<Space>(&compent))
        return lookup(space->exports, name);
    return {};
}

Result<CompentRef> Elaborator::resolve_name(CompentRef id, Span span) {
    std::set<CompentRef> seen;
    while (auto name = std::get_if<Name>(&ctx[id])) {
        if (!seen.insert(id).second)
            return Diag{DiagId::invalid_operation, span, "cyclic name binding"};
        if (pending.contains(id)) {
            auto binding = complete_binding(id, span);
            if (!binding)
                return binding.error();
            id = *binding;
            continue;
        }
        if (!name->target)
            return Diag{DiagId::unknown_name, span, "unbound name '" + name->spelling + "'"};
        id = *name->target;
    }
    return id;
}

Status Elaborator::import(const parser::Import& item, semantic::Scope& local) {
    auto target = use(item.space, local);
    if (!target)
        return target.error();
    auto space = std::get_if<Space>(&ctx[(*target).id]);
    if (!space)
        return Diag{DiagId::invalid_operation, (*target).span, "expected space for import"};
    for (const auto& [name, id] : space->exports) {
        auto previous = lookup(local.bindings, name);
        if (previous && *previous != id)
            return Diag{DiagId::duplicate_binding, (*target).span,
                        "conflicting import '" + name + "'"};
    }
    for (const auto& [name, id] : space->exports) {
        if (!lookup(local.bindings, name))
            local.bindings.emplace_back(name, id);
    }
    return std::monostate{};
}
} // namespace islang
