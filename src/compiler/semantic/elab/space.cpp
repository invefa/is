#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include "compiler/source/sources.hpp"

namespace islang {
Result<CompentRef> Elaborator::space(const parser::Scope& block, semantic::Scope& local,
                                     Span span, bool file_scope, std::vector<Diag>* diagnostics) {
    if (block.tail) {
        auto error = Diag{DiagId::invalid_operation, parsent[*block.tail].span,
                          "space has no tail result"};
        if (!diagnostics)
            return error;
        diagnostics->push_back(std::move(error));
    }
    struct Member {
        const parser::Declaration* declaration;
        CompentRef                 slot;
        std::size_t                position;
    };
    std::vector<Member> declarations;
    for (std::size_t i = 0; i < block.statements.size(); ++i) {
        const auto& item = block.statements[i];
        if (std::holds_alternative<parser::Import>(item) ||
            std::holds_alternative<parser::Export>(item))
            continue;
        if (auto destructuring = std::get_if<parser::Destructure>(&item)) {
            auto error = Diag{DiagId::invalid_operation, parsent[destructuring->pattern].span,
                              "destructuring requires a scope"};
            if (!diagnostics)
                return error;
            diagnostics->push_back(std::move(error));
            continue;
        }
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl || !decl->label) {
            auto ref = decl ? decl->target : std::holds_alternative<parser::Assignment>(item)
                ? std::get<parser::Assignment>(item).lhs : std::get<parser::DoStmt>(item).value;
            auto error = file_scope ?
                Diag{DiagId::invalid_module, parsent[ref].span, "expected a declaration or import in a module"} :
                Diag{DiagId::invalid_operation, span, "expected named space member"};
            if (!diagnostics)
                return error;
            diagnostics->push_back(std::move(error));
            continue;
        }
        const auto& name = *decl->label;
        if (lookup(local.bindings, name.text)) {
            auto error = Diag{DiagId::duplicate_binding, name.span,
                              "duplicate binding '" + name.text + "'"};
            if (!diagnostics)
                return error;
            diagnostics->push_back(std::move(error));
            continue;
        }
        auto slot = ctx.add(Name{name.text, {}});
        local.bindings.emplace_back(name.text, slot, name.span, slot);
        declarations.push_back({decl, slot, i});
    }
    for (const auto& member : declarations) {
        const auto& decl = *member.declaration;
        pending.emplace(member.slot, Pending{decl.target, &local, false, file_scope, decl.constraint,
                                             unbinding(decl)});
    }

    auto complete_space = [&]() -> Result<CompentRef> {
        Space result;
        std::vector<std::pair<std::size_t, std::size_t>> exports(block.statements.size());
        for (std::size_t i = 0; i < block.statements.size(); ++i) {
            if (auto include = std::get_if<parser::Import>(&block.statements[i])) {
                const auto begin = result.exports.size();
                const auto first_local = local.bindings.size();
                if (auto status = import(*include, local, &result); !status) {
                    if (!diagnostics)
                        return status.error();
                    diagnostics->push_back(status.error());
                }
                exports[i] = {begin, result.exports.size()};
                if (!include->exported)
                    for (auto j = first_local; j < local.bindings.size(); ++j)
                        result.private_members.emplace(local.bindings[j].name, parsent[include->space].span);
            }
        }
        for (const auto& [decl, slot, position] : declarations) {
            auto id = complete_binding(slot, decl->label->span);
            if (!id) {
                if (!diagnostics)
                    return id.error();
                pending.erase(slot);
                failed_bindings.emplace(slot, id.error());
                diagnostics->push_back(id.error());
                continue;
            }
            record(decl->label->span, *id, OccurrenceRole::binding);
            if (decl->exported) {
                const auto begin = result.exports.size();
                result.exports.emplace_back(decl->label->text, *id, decl->label->span, slot);
                exports[position] = {begin, begin + 1};
            } else {
                result.private_members.emplace(decl->label->text, decl->label->span);
            }
        }
        Bindings ordered;
        ordered.reserve(result.exports.size());
        for (auto [begin, end] : exports)
            for (auto i = begin; i < end; ++i)
                ordered.push_back(std::move(result.exports[i]));
        result.exports = std::move(ordered);
        // Finish unused fns too, while the space environment is still available.
        for (const auto& member : declarations) {
            auto target = std::get<Name>(ctx[member.slot]).target;
            if (target) {
                if (auto status = complete_fn(*target); !status) {
                    if (!diagnostics)
                        return status.error();
                    diagnostics->push_back(status.error());
                }
            }
        }
        for (const auto& item : block.statements) {
            if (auto control = std::get_if<parser::Export>(&item)) {
                auto exported = elaborate_export(*control, local);
                if (exported)
                    native_exports.push_back(std::move(*exported));
                else if (diagnostics)
                    diagnostics->push_back(exported.error());
                else
                    return exported.error();
            }
        }
        return ctx.add(std::move(result));
    };
    auto result = complete_space();
    if (!result) {
        for (const auto& item : declarations)
            pending.erase(item.slot);
    }
    return result;
}

const parser::Name* Elaborator::unbinding(const parser::Declaration& decl) const {
    if (!decl.label)
        return nullptr;
    auto unwrap = [&](parser::ParsentRef ref) -> const parser::AstNode& {
        while (const auto* group = std::get_if<parser::Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        return parsent[ref];
    };
    const auto* retain = std::get_if<parser::Retain>(&unwrap(decl.target).as);
    if (!retain || retain->resolve)
        return nullptr;
    const auto* name = std::get_if<parser::Name>(&unwrap(retain->operand).as);
    return name && !name->builtin && name->text == decl.label->text ? name : nullptr;
}

Result<CompentRef> Elaborator::complete_binding(CompentRef slot, Span where) {
    auto       item   = pending.find(slot);
    if (auto failure = failed_bindings.find(slot); failure != failed_bindings.end())
        return failure->second;
    const auto target = std::get<Name>(ctx[slot]).target;
    if (target)
        return *target;
    if (item == pending.end())
        return slot;
    if (item->second.active)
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
    const auto* self = item->second.unbinding;
    if (self)
        record(self->span, slot, OccurrenceRole::reference, where);
    auto value = self ? Result<CompentRef>{slot}
                    : fn ? elaborate_fn(*fn, env, node->span, true)
                    : elaborate_compent(definition, env, Access::normal, &constructed_region);
    if (!value)
        return value.error();
    if (auto status = check_constraint(item->second.constraint, *value, env); !status)
        return status.error();
    if (item->second.file_scope && constructed_region && std::holds_alternative<Region>(ctx[*value])) {
        auto initial = std::get<Region>(ctx[*value]).initial;
        if (!initial || !is_scalar(ctx.value_type(initial->id)))
            return Diag{DiagId::invalid_initializer, node->span,
                        "module region requires a scalar constant initializer"};
        auto constant = eval_constant(*initial);
        if (!constant)
            return constant.error();
        ctx.set_region_initial(*value, EntRef{*constant, initial->span});
        ctx.set_static(*value);
        owned.insert(*value);
    }
    if (*value != slot)
        ctx.bind_name(slot, *value);
    pending.erase(item);
    return *value;
}

Result<CompentRef> Elaborator::elaborate_path(const parser::Path& path, const semantic::Scope& env,
                                              std::optional<CompentRef> inferred_type, bool direct) {
    const auto* base_name = std::get_if<parser::Name>(&parsent[path.base].as);
    auto        base      = inferred_type && base_name && base_name->text == "_"
                                ? Result<CompentRef>{*inferred_type}
                                : elaborate_compent(path.base, env);
    if (!base)
        return base.error();

    return select_members(*base, path.names, direct);
}

Result<CompentRef> Elaborator::select_members(CompentRef current, std::span<const parser::Name> names,
                                               bool direct) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& name = names[i];
        auto target = lookup_member(current, name.text);
        if (!target)
            return missing_member(current, name);
        if (i + 1 == names.size()) {
            const auto id = direct ? target->target : target->retained_name.value_or(target->target);
            auto resolved = direct ? Result<CompentRef>{id} : resolve_name(id, name.span);
            if (!resolved)
                return resolved.error();
            record(name.span, *resolved, OccurrenceRole::reference, target->declaration);
            return *resolved;
        }
        auto resolved = interpret(target->retained_name.value_or(target->target), name.span, Access::normal,
                                  OccurrenceRole::reference, target->declaration);
        if (!resolved)
            return resolved.error();
        current = *resolved;
    }
    return current;
}

Result<CompentRef> Elaborator::interpret(CompentRef id, Span span, Access access,
                                         std::optional<OccurrenceRole> role,
                                         std::optional<Span> declaration) {
    auto resolved = [&]() -> Result<CompentRef> {
        if (access != Access::direct)
            return resolve_name(id, span);
        if (auto failure = failed_bindings.find(id); failure != failed_bindings.end())
            return failure->second;
        if (pending.contains(id))
            return complete_binding(id, span);
        return id;
    }();
    if (!resolved)
        return resolved.error();
    if (role)
        record(span, *resolved, *role, declaration);
    if (access == Access::normal && std::holds_alternative<ConstScope>(ctx[*resolved]))
        return evaluate_constscope(*resolved, span);
    return resolved;
}

Diag Elaborator::missing_member(CompentRef owner, const parser::Name& name) const {
    if (const auto* space = std::get_if<Space>(&ctx[owner])) {
        if (auto member = space->private_members.find(name.text); member != space->private_members.end())
            return {DiagId::unknown_member, name.span, "member '" + name.text + "' is private",
                    Severity::error, {{member->second, "mark this binding with 'pub' to export it"}}};
    }
    auto description = ctx.is_type(owner) ? ctx.describe_type(owner) : ctx.describe_compent(owner);
    return {DiagId::unknown_member, name.span, "unknown member '" + name.text + "' on " + description};
}

const Binding* Elaborator::lookup_member(CompentRef parent, std::string_view name) const {
    if (confirmed_members) {
        auto known = confirmed_members->find({parent, std::string(name)});
        if (known != confirmed_members->end())
            return &known->second;
    }
    auto resolve = [&]() -> const Binding* {
        const auto& compent = ctx[parent];
        if (auto structure = std::get_if<Struct>(&compent))
            return find_binding(structure->members, name);
        if (auto union_type = std::get_if<Union>(&compent))
            return find_binding(union_type->members, name);
        if (auto enum_type = std::get_if<Enum>(&compent))
            return find_binding(enum_type->members, name);
        if (auto pack = std::get_if<Pack>(&compent))
            return find_binding(pack->members, name);
        if (auto tuple = std::get_if<Tuple>(&compent))
            return find_binding(tuple->members, name);
        if (auto space = std::get_if<Space>(&compent))
            return find_binding(space->exports, name);
        return nullptr;
    };
    const auto* result = resolve();
    if (result && probing_subject && probing_members)
        probing_members->try_emplace({parent, std::string(name)}, *result);
    return result;
}

Result<CompentRef> Elaborator::resolve_name(CompentRef id, Span span) {
    std::set<CompentRef> seen;
    while (auto name = std::get_if<Name>(&ctx[id])) {
        if (auto failure = failed_bindings.find(id); failure != failed_bindings.end())
            return failure->second;
        if (!seen.insert(id).second)
            return id;
        if (pending.contains(id)) {
            auto binding = complete_binding(id, span);
            if (!binding)
                return binding.error();
            if (*binding == id)
                return id;
            id = *binding;
            continue;
        }
        if (!name->target)
            return id;
        id = *name->target;
    }
    return id;
}

Result<CompentRef> Elaborator::select_space(const parser::SpaceSelection& selection,
                                             const semantic::Scope& env) {
    auto base = use(selection.base, env);
    if (!base)
        return base.error();
    auto source = std::get_if<Space>(&ctx[base->id]);
    if (!source)
        return Diag{DiagId::invalid_operation, base->span, "expected space for member selection"};

    Space selected;
    auto add = [&](Binding binding, Span span) -> Status {
        auto previous = lookup(selected.exports, binding.name);
        if (previous && *previous != binding.target)
            return Diag{DiagId::duplicate_binding, span, "conflicting selection '" + binding.name + "'"};
        if (!previous)
            selected.exports.push_back(std::move(binding));
        return std::monostate{};
    };

    for (const auto& item : selection.items) {
        if (!item.name) {
            for (const auto& binding : source->exports) {
                if (auto status = add(binding, item.span); !status)
                    return status.error();
            }
            continue;
        }
        const auto* binding = find_binding(source->exports, item.name->text);
        if (!binding)
            return missing_member(base->id, *item.name);
        record(item.name->span, binding->target, OccurrenceRole::reference, binding->declaration);
        auto projected = *binding;
        if (item.alias) {
            projected.name = item.alias->text;
            record(item.alias->span, binding->target, OccurrenceRole::binding, binding->declaration);
        }
        if (auto status = add(std::move(projected), item.span); !status)
            return status.error();
    }
    return ctx.add(std::move(selected));
}

Status Elaborator::import(const parser::Import& item, semantic::Scope& local, Space* exports,
                          std::optional<EntRef>* effect) {
    auto target = use(item.space, local);
    if (!target)
        return target.error();
    auto space = std::get_if<Space>(&ctx[(*target).id]);
    if (!space) {
        if (!item.fallback_name)
            return Diag{DiagId::invalid_operation, target->span, "expected space for import"};
        const auto& name = *item.fallback_name;
        if (sources) {
            const auto& controls = sources->containing(target->span).controls;
            if (controls.restricted && !controls.sugars.contains(parser::Sugar::inferred_binding_name))
                return Diag{DiagId::invalid_operation, name.span,
                            "inferred_binding_name requires #sugar; write 'use " +
                            name.text + " = " + name.text + "'"};
        }
        if (exports && lookup(local.bindings, name.text))
            return Diag{DiagId::duplicate_binding, name.span, "duplicate binding '" + name.text + "'"};
        const parser::Declaration alias{name, item.space, item.exported, false, {},
                                        parser::BindingConstraint{}};
        auto status = establish_binding(alias, target->id, local);
        if (!status)
            return status;
        if (exports && item.exported)
            exports->exports.emplace_back(name.text, target->id, name.span);
        if (effect)
            *effect = adopt_region(*target);
        return std::monostate{};
    }
    for (const auto& binding : space->exports) {
        auto previous = lookup(local.bindings, binding.name);
        if ((previous && *previous != binding.target) ||
            (item.exported && exports && lookup(exports->exports, binding.name)))
            return Diag{DiagId::duplicate_binding, (*target).span,
                        "conflicting import '" + binding.name + "'"};
    }
    for (const auto& binding : space->exports) {
        if (!lookup(local.bindings, binding.name))
            local.bindings.push_back(binding);
        if (item.exported && exports)
            exports->exports.push_back(binding);
    }
    return std::monostate{};
}
} // namespace islang
