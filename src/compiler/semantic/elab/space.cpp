#include "elaborator.hpp"
#include "compiler/source/sources.hpp"
#include <algorithm>
#include <deque>

namespace islang {
void Elaborator::admit_space(const Space& value, SemTree& program) {
    // A declaration can grow the entity table while admitting a field.
    const auto initialization = value.initialization;
    for (const auto& step : initialization) {
        if (const auto* candidate = std::get_if<EntRef>(&step)) {
            if (adopt_region(candidate->id))
                declare_region(program, *candidate, ctx.region_of(candidate->id)->initial);
        } else {
            const auto& setup = std::get<SpaceSetup>(step);
            if (admitted_space_setups.insert(setup).second)
                program.statements.insert(program.statements.end(), setup->begin(), setup->end());
        }
    }
}

Status Elaborator::admit_artifact_region(EntRef candidate) {
    if (region_adopted(candidate.id))
        return std::monostate{};
    const auto* region = std::get_if<Region>(&ctx[candidate.id]);
    if (!region)
        return std::monostate{};
    const auto initial = region->initial;
    if (!initial || !is_scalar(ctx.value_basetype(initial->id)))
        return Diag{DiagId::invalid_initializer, candidate.span,
                    "module region requires a scalar constant initializer"};
    auto constant = eval_constant(*initial);
    if (!constant)
        return constant.error();
    ctx.set_region_initial(candidate.id, EntRef{*constant, initial->span});
    ctx.set_static(candidate.id);
    adopt_region(candidate.id);
    return std::monostate{};
}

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
        std::vector<EntRef>        regions{};
    };
    std::deque<parser::Declaration> computed_declarations;
    std::vector<std::optional<parser::ParsentRef>> expansions(block.statements.size());
    std::vector<Member> declarations;
    declarations.reserve(block.statements.size());
    auto register_member = [&](const parser::Declaration& declaration, std::size_t position) -> Status {
        const auto& name = *declaration.label;
        if (auto previous = lookup(local.bindings, name.text)) {
            auto item = pending.find(*previous);
            if (item != pending.end() && (declaration.overload || declaration.named_callable)) {
                item->second.overloads.emplace_back(declaration.target, name.span);
                item->second.exported |= declaration.exported;
                if (trace && declaration.named_callable)
                    trace->named_overloads.emplace(name.span.begin, name.span.end);
                return std::monostate{};
            }
            return Diag{DiagId::duplicate_binding, name.span, "duplicate binding '" + name.text + "'"};
        }
        auto slot = ctx.add(Name{name.text, {}});
        local.bindings.emplace_back(name.text, slot, name.span, slot, declaration.computed_name.has_value());
        auto& member = declarations.emplace_back(Member{&declaration, slot, position});
        pending.emplace(slot, Pending{declaration.target, &local, false, file_scope, declaration.constraint,
                                      retained_binding(declaration, local), &member.regions});
        pending.at(slot).private_owner = span;
        pending.at(slot).exported = declaration.exported;
        pending.at(slot).starts_overload = declaration.overload;
        return std::monostate{};
    };
    auto report = [&](const Status& status) {
        if (!status && diagnostics)
            diagnostics->push_back(status.error());
        return bool(status) || diagnostics;
    };
    auto forget_members = [&]() {
        for (const auto& member : declarations)
            pending.erase(member.slot);
    };
    for (std::size_t i = 0; i < block.statements.size(); ++i) {
        const auto& item = block.statements[i];
        if (std::holds_alternative<parser::Import>(item) ||
            std::holds_alternative<parser::Export>(item))
            continue;
        if (const auto* expr = std::get_if<parser::DoStmt>(&item); expr && !expr->deferred) {
            expansions[i] = expanding_statement(expr->value);
            if (expansions[i])
                continue;
        }
        auto decl = std::get_if<parser::Declaration>(&item);
        if (decl && decl->operator_pattern)
            continue;
        if (decl && decl->computed_name)
            continue;
        if (!decl || !decl->label) {
            auto ref = decl ? decl->target : std::holds_alternative<parser::Assignment>(item)
                ? std::get<parser::Assignment>(item).lhs : std::get<parser::DoStmt>(item).value;
            auto error = file_scope ?
                Diag{DiagId::invalid_module, parsent[ref].span, "expected a declaration or import in a module"} :
                Diag{DiagId::invalid_operation, span, "expected named space member"};
            if (!diagnostics) {
                forget_members();
                return error;
            }
            diagnostics->push_back(std::move(error));
            continue;
        }
        if (auto status = register_member(*decl, i); !report(status)) {
            forget_members();
            return status.error();
        }
    }

    auto complete_space = [&]() -> Result<CompentRef> {
        Space result;
        std::vector<std::vector<SpaceStep>> initialization(block.statements.size());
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
                initialization[i].swap(result.initialization);
                exports[i] = {begin, result.exports.size()};
                if (!include->exported)
                    for (auto j = first_local; j < local.bindings.size(); ++j)
                        result.private_members.emplace(local.bindings[j].name, parsent[include->space].span);
            }
        }
        for (std::size_t i = 0; i < block.statements.size(); ++i) {
            if (expansions[i]) {
                auto expanded = expand_form_members(*expansions[i], local, true);
                if (!expanded) {
                    if (!diagnostics)
                        return expanded.error();
                    diagnostics->push_back(expanded.error());
                    continue;
                }
                const auto begin = result.exports.size();
                for (auto& member : expanded->bindings) {
                    if (member.exported)
                        result.exports.push_back(std::move(member.binding));
                    else
                        result.private_members.emplace(member.binding.name,
                            member.binding.declaration.value_or(parsent[*expansions[i]].span));
                }
                exports[i] = {begin, result.exports.size()};
                initialization[i] = std::move(expanded->initialization);
                continue;
            }
            const auto* decl = std::get_if<parser::Declaration>(&block.statements[i]);
            if (!decl || !decl->computed_name)
                continue;
            auto resolved = resolve_binding(*decl, local);
            if (!resolved) {
                if (!diagnostics)
                    return resolved.error();
                diagnostics->push_back(resolved.error());
                continue;
            }
            auto& stored = computed_declarations.emplace_back(std::move(*resolved));
            if (auto status = register_member(stored, i); !report(status))
                return status.error();
        }
        for (const auto& item : block.statements)
            if (const auto* decl = std::get_if<parser::Declaration>(&item); decl && decl->operator_pattern)
                if (auto status = register_operator(*decl, local, &result); !report(status))
                    return status.error();
        for (auto& [decl, slot, position, created] : declarations) {
            const bool exported = pending.contains(slot) ? pending.at(slot).exported || decl->exported :
                ctx.binding_exposed(slot) || decl->exported;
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
            if (decl->is_static && !file_scope) {
                const auto candidate = std::ranges::find(created, *id, &EntRef::id);
                if (candidate == created.end())
                    return Diag{DiagId::invalid_operation, decl->label->span,
                                "static declaration requires a newly constructed region"};
                if (auto status = promote_static_region(*candidate, true); !status)
                    return status.error();
            }
            initialization[position].assign(created.begin(), created.end());
            if (const auto* nested = std::get_if<Space>(&ctx[*id]))
                initialization[position].insert(initialization[position].end(),
                    nested->initialization.begin(), nested->initialization.end());
            if (exported) {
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
        for (const auto& items : initialization)
            for (const auto& step : items) {
                const auto* candidate = std::get_if<EntRef>(&step);
                if (file_scope) {
                    auto status = candidate ? admit_artifact_region(*candidate) : Status{
                        Diag{DiagId::invalid_initializer, span, "artifact space requires constant initializers"}};
                    if (!status) {
                        if (!diagnostics)
                            return status.error();
                        diagnostics->push_back(status.error());
                    }
                } else if (!candidate || !region_adopted(candidate->id)) {
                    result.initialization.push_back(step);
                }
            }
        // Finish unused fns too, while the space environment is still available.
        for (const auto& member : declarations) {
            auto target = std::get<Name>(ctx[member.slot]).target;
            if (target) {
                auto finish = [&]() -> Status {
                    const auto* set = std::get_if<Symbol>(&ctx[*target]);
                    if (!set)
                        return complete_fn(*target);
                    const auto candidates = set->candidates;
                    for (auto candidate : candidates)
                        if (auto status = complete_fn(candidate.id); !status)
                            return status.error();
                    return std::monostate{};
                };
                if (auto status = finish(); !status) {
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
    if (!result)
        forget_members();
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
    selected.initialization = source->initialization;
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
            selected.operators = source->operators;
            for (const auto& binding : source->exports) {
                if (auto status = add(binding, item.span); !status)
                    return status.error();
            }
            continue;
        }
        const auto* binding = lookup_member(base->id, item.name->text, item.name->span, &env);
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
                          SemTree* program) {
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
        if (program && adopt_region(target->id))
            declare_region(*program, *target, ctx.region_of(target->id)->initial);
        return std::monostate{};
    }
    for (const auto& binding : space->exports) {
        auto previous = lookup(local.bindings, binding.name);
        if ((previous && *previous != binding.target && (!space->pattern_site || exports)) ||
            (item.exported && exports && lookup(exports->exports, binding.name)))
            return Diag{DiagId::duplicate_binding, (*target).span,
                        "conflicting import '" + binding.name + "'"};
    }
    // Operator registration can grow the compent table. Ordinary imports do
    // not need a copy of the imported space.
    std::optional<Space> imported_space;
    if (!space->operators.empty()) {
        imported_space = *space;
        space = &*imported_space;
        if (auto status = import_operators(space->operators, local, target->span,
                                          item.exported && exports ? &exports->operators : nullptr); !status)
            return status;
    }
    for (const auto& binding : space->exports) {
        if (space->pattern_site && !exports) {
            const auto site = *space->pattern_site;
            const bool direct = binding.declaration && site.begin <= binding.declaration->begin &&
                binding.declaration->end <= site.end;
            const parser::Declaration declaration{
                parser::Name{binding.name, direct ? *binding.declaration : site}, item.space};
            if (auto status = establish_binding(declaration, binding.target, local, false,
                                               direct ? std::nullopt : binding.declaration, !direct); !status)
                return status;
        } else if (!lookup(local.bindings, binding.name)) {
            local.bindings.push_back(binding);
        }
        if (item.exported && exports)
            exports->exports.push_back(binding);
    }
    if (exports) {
        exports->initialization.insert(exports->initialization.end(),
            space->initialization.begin(), space->initialization.end());
    }
    if (program)
        admit_space(*space, *program);
    return std::monostate{};
}
} // namespace islang
