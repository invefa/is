#include "elaborator.hpp"

namespace islang {
Result<EntityId> Elaborator::space(const syntax::Block& block, Environment& local,
                                   SourceSpan span) {
    if (block.tail)
        return Diagnostic{DiagnosticCode::invalid_operation, tree[*block.tail].span,
                          "space has no tail result"};
    for (const auto& item : block.statements) {
        auto decl = std::get_if<syntax::Declaration>(&item);
        if (!decl || !decl->label)
            return Diagnostic{DiagnosticCode::invalid_operation, span,
                              "expected named space member"};
        const auto& name = *decl->label;
        if (lookup(local.bindings, name.text))
            return Diagnostic{DiagnosticCode::duplicate_binding, name.span,
                              "duplicate binding '" + name.text + "'"};
        auto slot = entities.add(NameEntity{name.text, {}});
        local.bindings.emplace_back(name.text, slot);
        pending.emplace(slot, Pending{decl->target, &local});
    }
    Space result;
    for (std::size_t i = 0; i < block.statements.size(); ++i) {
        const auto& decl = std::get<syntax::Declaration>(block.statements[i]);
        auto        slot = local.bindings[i].second;
        auto        id   = complete_binding(slot, decl.label->span);
        if (!id)
            return id.error();
        if (decl.exported)
            result.exports.emplace_back(decl.label->text, *id);
    }
    // Finish unused functions too, while the space environment is still available.
    for (const auto& binding : local.bindings) {
        auto target = std::get<NameEntity>(entities[binding.second]).target;
        if (auto status = complete_function(*target); !status)
            return status.error();
    }
    return entities.add(std::move(result));
}

Result<EntityId> Elaborator::complete_binding(EntityId slot, SourceSpan where) {
    auto       item   = pending.find(slot);
    const auto target = std::get<NameEntity>(entities[slot]).target;
    if (target)
        return *target;
    if (item == pending.end() || item->second.active)
        return Diagnostic{DiagnosticCode::invalid_operation, where, "cyclic space binding"};

    item->second.active    = true;
    auto        definition = item->second.definition;
    const auto& env        = *item->second.environment;
    const auto* node       = &tree[definition];
    while (auto group = std::get_if<syntax::Group>(&node->form)) {
        if (!group->inner)
            break;
        node = &tree[*group->inner];
    }

    auto fn    = std::get_if<syntax::Function>(&node->form);
    auto value = fn ? function(*fn, env, node->span, true) : entity(definition, env);
    if (!value)
        return value.error();
    entities.bind_name(slot, *value);
    pending.erase(item);
    return *value;
}

Result<EntityId> Elaborator::path(const syntax::Path& path, const Environment& env) {
    const auto& first  = path.names.front();
    auto        target = env.resolve(first.text);
    if (!target)
        return Diagnostic{DiagnosticCode::unknown_name, first.span,
                          "unknown name '" + first.text + "'"};
    for (std::size_t i = 1; i < path.names.size(); ++i) {
        const auto& name     = path.names[i];
        auto        resolved = resolve_name(*target, name.span);
        if (!resolved)
            return resolved.error();
        if (std::holds_alternative<ConstScope>(entities[*resolved])) {
            resolved = force(*resolved, name.span);
            if (!resolved)
                return resolved.error();
        }
        const auto& parent = entities[*resolved];
        if (auto type = std::get_if<Structure>(&parent))
            target = lookup(type->members, name.text);
        else if (auto space = std::get_if<Space>(&parent))
            target = lookup(space->exports, name.text);
        else
            target.reset();
        if (!target)
            return Diagnostic{DiagnosticCode::unknown_member, name.span,
                              "unknown member '" + name.text + "'"};
    }
    return *target;
}

Result<EntityId> Elaborator::resolve_name(EntityId id, SourceSpan span) {
    std::set<EntityId> seen;
    while (auto name = std::get_if<NameEntity>(&entities[id])) {
        if (!seen.insert(id).second)
            return Diagnostic{DiagnosticCode::invalid_operation, span, "cyclic name binding"};
        if (pending.contains(id)) {
            auto binding = complete_binding(id, span);
            if (!binding)
                return binding.error();
            id = *binding;
            continue;
        }
        if (!name->target)
            return Diagnostic{DiagnosticCode::unknown_name, span,
                              "unbound name '" + name->spelling + "'"};
        id = *name->target;
    }
    return id;
}

Status Elaborator::import(const syntax::Import& item, Environment& local) {
    auto target = use(item.space, local);
    if (!target)
        return target.error();
    auto space = std::get_if<Space>(&entities[(*target).id]);
    if (!space)
        return Diagnostic{DiagnosticCode::invalid_operation, (*target).span,
                          "expected space for import"};
    for (const auto& [name, id] : space->exports) {
        auto previous = lookup(local.bindings, name);
        if (previous && *previous != id)
            return Diagnostic{DiagnosticCode::duplicate_binding, (*target).span,
                              "conflicting import '" + name + "'"};
        if (!previous)
            local.bindings.emplace_back(name, id);
    }
    return std::monostate{};
}
} // namespace islang
