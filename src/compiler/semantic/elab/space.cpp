#include "elaborator.hpp"
#include "compiler/source/sources.hpp"

namespace islang {
Result<CompentRef> Elaborator::space(const parser::Scope& block, semantic::LexicalScope& local,
                                     Span span, bool file_scope, std::vector<Diag>* diagnostics) {
    local.references.definition_boundary = true;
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

Result<CompentRef> Elaborator::select_space(const parser::SpaceSelection& selection,
                                             const semantic::LexicalScope& env) {
    auto base = resolve_compent(selection.base, env);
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
        const auto* binding = lookup_member(base->id, item.name->text, &env);
        if (!binding)
            return missing_member(base->id, *item.name, &env);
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

Status Elaborator::import(const parser::Import& item, semantic::LexicalScope& local, Space* exports,
                          std::optional<EntRef>* effect) {
    auto target = resolve_compent(item.space, local);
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
        if (effect && adopt_region(target->id))
            *effect = *target;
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
