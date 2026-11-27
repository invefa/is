#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::space(const parser::Scope& block, semantic::Scope& local,
                                     Span span) {
    if (block.tail)
        return Diag{DiagId::invalid_operation, parsent[*block.tail].span,
                    "space has no tail result"};
    for (const auto& item : block.statements) {
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl || !decl->label)
            return Diag{DiagId::invalid_operation, span, "expected named space member"};
        const auto& name = *decl->label;
        if (lookup(local.bindings, name.text))
            return Diag{DiagId::duplicate_binding, name.span,
                        "duplicate binding '" + name.text + "'"};
        auto slot = ctx.add(Name{name.text, {}});
        local.bindings.emplace_back(name.text, slot);
        pending.emplace(slot, Pending{decl->target, &local});
    }
    Space result;
    for (std::size_t i = 0; i < block.statements.size(); ++i) {
        const auto& decl = std::get<parser::Declaration>(block.statements[i]);
        auto        slot = local.bindings[i].second;
        auto        id   = complete_binding(slot, decl.label->span);
        if (!id)
            return id.error();
        if (decl.exported)
            result.exports.emplace_back(decl.label->text, *id);
    }
    // Finish unused fns too, while the space environment is still available.
    for (const auto& binding : local.bindings) {
        auto target = std::get<Name>(ctx[binding.second]).target;
        if (auto status = complete_fn(*target); !status)
            return status.error();
    }
    return ctx.add(std::move(result));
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

    auto fn    = std::get_if<parser::Fn>(&node->as);
    auto value = fn ? elaborate_fn(*fn, env, node->span, true) : elaborate_compent(definition, env);
    if (!value)
        return value.error();
    ctx.bind_name(slot, *value);
    pending.erase(item);
    return *value;
}

Result<CompentRef> Elaborator::path(const parser::Path& path, const semantic::Scope& env) {
    const auto& first  = path.names.front();
    auto        target = env.resolve(first.text);
    if (!target)
        return Diag{DiagId::unknown_name, first.span, "unknown name '" + first.text + "'"};
    for (std::size_t i = 1; i < path.names.size(); ++i) {
        const auto& name     = path.names[i];
        auto        resolved = resolve_name(*target, name.span);
        if (!resolved)
            return resolved.error();
        if (std::holds_alternative<ConstScope>(ctx[*resolved])) {
            resolved = evaluate_constscope(*resolved, name.span);
            if (!resolved)
                return resolved.error();
        }
        const auto& parent = ctx[*resolved];
        if (auto type = std::get_if<Struct>(&parent))
            target = lookup(type->members, name.text);
        else if (auto space = std::get_if<Space>(&parent))
            target = lookup(space->exports, name.text);
        else
            target.reset();
        if (!target)
            return Diag{DiagId::unknown_member, name.span, "unknown member '" + name.text + "'"};
    }
    return *target;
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
        if (!previous)
            local.bindings.emplace_back(name, id);
    }
    return std::monostate{};
}
} // namespace islang
