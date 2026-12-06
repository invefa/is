#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include "compiler/semantic/captures.hpp"
#include <algorithm>
#include <ranges>

namespace islang {
Status Elaborator::promote_static_region(EntRef place, bool on_admission) {
    const auto* region = ctx.region_of(place.id);
    const auto initial = region->initial;
    if (!initial || !is_scalar(ctx.value_basetype(initial->id)))
        return Diag{DiagId::invalid_initializer, place.span,
                    "static region requires a scalar constant initializer"};
    auto constant = eval_constant(*initial);
    if (!constant)
        return constant.error();
    ctx.set_region_initial(place.id, EntRef{*constant, initial->span});
    if (on_admission)
        pending_static_regions.insert(place.id);
    else
        ctx.set_static(place.id);
    return std::monostate{};
}

bool Elaborator::adopt_region(CompentRef id) {
    if (!std::holds_alternative<Region>(ctx[id]) || !adopted_regions.insert(id).second)
        return false;
    if (pending_static_regions.erase(id))
        ctx.set_static(id);
    return true;
}

bool Elaborator::region_adopted(CompentRef id) const {
    return adopted_regions.contains(id);
}

void Elaborator::release_region(CompentRef id) {
    adopted_regions.erase(id);
}

std::set<CompentRef> Elaborator::needed_local_regions(const SemTree& program,
                                                     std::span<const EntRef> candidates,
                                                     bool include_local) const {
    auto needed = referenced_regions(program, ctx, include_local);
    for (auto region = candidates.rbegin(); region != candidates.rend(); ++region) {
        if (!needed.contains(region->id))
            continue;
        if (auto initial = ctx.region_of(region->id)->initial)
            needed.merge(referenced_regions(SemTree{.tail = initial}, ctx));
    }
    return needed;
}

namespace {
bool complete_struct(const Compctx& ctx, const Struct& type, const StructInit& initial, Span span) {
    for (std::size_t i = 0; i < type.fields.size(); ++i) {
        auto value = ctx.field_initializer(type.fields[i], initial.arguments, i, span);
        if (!value)
            return false;
        if (auto nested = std::get_if<StructInit>(&ctx[value->id]);
            nested && !complete_struct(ctx, type_as<Struct>(ctx[nested->type]), *nested, value->span))
            return false;
    }
    return true;
}
} // namespace

void Elaborator::declare_region(SemTree& scope, EntRef place, std::optional<EntRef> initial,
                                bool use_defaults) {
    if (ctx.region_of(place.id)->is_static)
        return;
    if (initial) {
        auto init = std::get_if<InstanceInit>(&ctx[initial->id]);
        if (init && init->instance.id == place.id) {
            const auto& steps = init->program.statements;
            scope.statements.insert(scope.statements.end(), steps.begin(), steps.end());
            return;
        }
    }
    const auto* region = ctx.region_of(place.id);
    if (!initial && use_defaults)
        initial = ctx.implicit_initializer(region->type, place.span);
    if (auto structure = type_if<Struct>(&ctx[region->type]);
        structure && (!initial || std::holds_alternative<StructInit>(ctx[initial->id]))) {
        const auto* init = initial ? std::get_if<StructInit>(&ctx[initial->id]) : nullptr;
        if (use_defaults && init && complete_struct(ctx, *structure, *init, initial->span)) {
            scope.statements.emplace_back(Declare{place, initial});
            return;
        }
        scope.statements.emplace_back(Declare{place, {}, true});
        // Copy references out before emitting field places, which can grow Compctx.
        auto                fields = structure->fields;
        std::vector<EntRef> arguments;
        if (initial)
            arguments = std::get<StructInit>(ctx[initial->id]).arguments;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            auto field = fields[i];
            auto value = ctx.field_initializer(field, arguments, i, place.span, use_defaults);
            declare_region(scope, {ctx.field_place(place.id, field), place.span}, value, use_defaults);
        }
        return;
    }
    scope.statements.emplace_back(Declare{place, initial});
}

Result<CompentRef> Elaborator::region(const parser::Let& declaration_syntax, const semantic::LexicalScope& env,
                                      Span span, bool* constructed_region) {
    std::optional<CompentRef> type;
    if (declaration_syntax.type) {
        auto declared = elaborate_type(*declaration_syntax.type, env);
        if (!declared)
            return declared.error();
        type = *declared;
    }
    std::optional<EntRef> initializer;
    bool direct_construction = false;
    if (declaration_syntax.initial) {
        auto initial = [&]() -> Result<EntRef> {
            const auto& syntax = parsent[*declaration_syntax.initial];
            const auto* term = &syntax;
            while (auto group = std::get_if<parser::Group>(&term->as)) {
                if (!group->inner)
                    break;
                term = &parsent[*group->inner];
            }
            if (!type)
                if (auto application = std::get_if<parser::PattApplication>(&term->as)) {
                    auto result = apply_patt(*application, env, true);
                    if (!result)
                        return result.error();
                    return EntRef{*result, syntax.span};
                }
            direct_construction = std::holds_alternative<parser::BracedInit>(term->as);
            if (type && has_type<SumType>(ctx[*type]))
                return runtime_value(*declaration_syntax.initial, env, type);
            if (auto init = std::get_if<parser::BracedInit>(&syntax.as)) {
                auto id = elaborate_braced_init(*init, env, type);
                if (!id)
                    return id.error();
                record(syntax.span, *id, OccurrenceRole::expression);
                return EntRef{*id, syntax.span};
            }
            if (std::holds_alternative<parser::Literal>(term->as) ||
                std::holds_alternative<parser::ArrayInit>(term->as) ||
                std::holds_alternative<parser::Tuple>(term->as) ||
                std::holds_alternative<parser::BracedInit>(term->as) ||
                std::holds_alternative<parser::Match>(term->as) ||
                (type && (std::holds_alternative<parser::Scope>(term->as) ||
                          std::holds_alternative<parser::Conditional>(term->as))))
                return runtime_value(*declaration_syntax.initial, env, type);
            return resolve_compent(*declaration_syntax.initial, env);
        }();
        if (!initial)
            return initial.error();

        if (!type)
            if (const auto* source = std::get_if<Space>(&ctx[initial->id])) {
                auto result = *source;
                const auto access = declaration_syntax.mut ? RegionAccess::writable : RegionAccess::immutable;
                for (auto& binding : result.exports) {
                    const auto location = binding.declaration.value_or(initial->span);
                    auto value_type = ctx.type_of_value(binding.target);
                    if (value_type == Compctx::unit) {
                        const auto value = read_value({binding.target, location});
                        if (value.id != Compctx::unit)
                            result.initialization.emplace_back(
                                std::make_shared<const std::vector<SemNode>>(std::vector<SemNode>{DoStmt{value}}));
                        binding.target = Compctx::unit;
                        binding.retained_name.reset();
                        continue;
                    }
                    if (!value_type || !is_stored_value(isvm::value_representation(binding.target, ctx)))
                        return Diag{DiagId::invalid_initializer, location,
                                    "space member '" + binding.name + "' cannot initialize a region"};
                    auto value = read_value({binding.target, location});
                    binding.target = ctx.add(Region{*value_type, access, value});
                    binding.retained_name.reset();
                    space_owned_regions.insert(binding.target);
                    result.initialization.emplace_back(EntRef{binding.target, location});
                }
                result.private_members.clear();
                return ctx.add(std::move(result));
            }

        if (auto init = std::get_if<StructInit>(&ctx[initial->id])) {
            if (type && *type != init->type)
                return Diag{DiagId::invalid_initializer, initial->span,
                            "incompatible struct initializer"};
            type        = init->type;
            initializer = *initial;
        } else {
            auto initial_type = ctx.type_of_value(initial->id);
            if (!is_stored_value(isvm::value_representation(initial->id, ctx)) || (type && type != initial_type))
                return Diag{DiagId::invalid_initializer, initial->span,
                            "incompatible region initializer"};
            type        = initial_type;
            initializer = read_value(*initial);
        }
    }
    if (!type)
        return Diag{DiagId::expected_type, span, "region requires a type or initializer"};
    if (constructed_region)
        *constructed_region = true;
    auto access = declaration_syntax.mut ? RegionAccess::writable : RegionAccess::immutable;
    if (initializer && direct_construction) {
        if (auto init = std::get_if<InstanceInit>(&ctx[initializer->id]);
            init && has_type<Struct>(ctx[init->type])) {
            auto instance = init->instance.id;
            ctx.set_region_access(instance, access);
            ctx.set_region_initial(instance, *initializer);
            return instance;
        }
    }
    return ctx.add(Region{*type, access, initializer});
}

Result<std::vector<CompentRef>>
Elaborator::elaborate_regions(const parser::Scope& block, semantic::LexicalScope& local, Span span,
                              std::vector<CompentRef>* static_regions) {
    const bool union_type = static_regions == nullptr;
    auto       invalid    = [union_type](Span where) {
        return Diag{DiagId::invalid_operation, where,
                    union_type ? "unsupported union construction statement"
                                        : "unsupported struct construction statement"};
    };
    std::vector<CompentRef> regions;
    auto add_region = [&](CompentRef id, bool is_static, Span where) -> Status {
        if (is_static && union_type)
            return invalid(where);
        auto initial = std::get<Region>(ctx[id]).initial;
        if (initial) {
            if (union_type)
                return Diag{DiagId::invalid_initializer, initial->span,
                            "union region initializers require a selected member"};
            const auto value_type = isvm::value_representation(initial->id, ctx);
            if (!is_stored_value(value_type) || (is_static && !is_scalar(value_type)))
                return Diag{DiagId::invalid_initializer, initial->span,
                            "unsupported constant field initializer"};
            auto value = eval_constant(*initial);
            if (!value)
                return value.error();
            ctx.set_region_initial(id, EntRef{*value, initial->span});
        }
        if (is_static) {
            if (!initial)
                return Diag{DiagId::invalid_initializer, where,
                            "static region requires a scalar constant initializer"};
            ctx.set_static(id);
            static_regions->push_back(id);
        } else {
            ctx.inherit_region_access(id);
            regions.push_back(id);
        }
        return std::monostate{};
    };
    std::set<std::string> explicit_names;
    std::set<std::string> expanded_names;
    for (const auto& item : block.statements)
        if (auto decl = std::get_if<parser::Declaration>(&item); decl && decl->label)
            explicit_names.insert(decl->label->text);
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            const auto first = local.bindings.size();
            if (auto status = import(*include, local); !status)
                return status.error();
            for (auto index = first; index < local.bindings.size(); ++index)
                local.bindings[index].private_module = include->exported ? std::nullopt : local.composite_module;
            continue;
        }

        if (const auto* expr = std::get_if<parser::DoStmt>(&item)) {
            if (auto form = expanding_statement(expr->value)) {
                auto expanded = expand_form_members(*form, local, false);
                if (!expanded)
                    return expanded.error();
                for (const auto& member : expanded->bindings)
                    if (member.constructed_region && adopt_region(member.binding.target))
                        if (auto status = add_region(member.binding.target, member.is_static,
                                                     parsent[*form].span); !status)
                            return status.error();
                continue;
            }
        }

        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl)
            return invalid(span);
        if (decl->is_static && union_type)
            return invalid(parsent[decl->target].span);
        auto effect = declaration(*decl, local, Admission::constructed_here);
        if (!effect)
            return effect.error();
        if (!*effect)
            continue;

        const auto id = (**effect).id;
        if (auto status = add_region(id, decl->is_static, (**effect).span); !status)
            return status.error();
        if (decl->expand_members) {
            const auto location = decl->label->span;
            const auto type = ctx.region_of(id)->type;
            const auto* structure = type_if<Struct>(&ctx[type]);
            if (union_type || !structure)
                return Diag{DiagId::invalid_operation, location, "member expansion requires a struct field of struct type"};
            const auto fields = structure->fields;
            const auto members = structure->members;
            std::vector<SemanticTrace::ForwardedMember> expansion;
            for (const auto& member : members) {
                if (member.name.empty() || !member_visible(member, location) ||
                    explicit_names.contains(member.name) || lookup(local.bindings, member.name))
                    continue;
                std::vector<CompentRef> path;
                auto base = member.target;
                while (const auto* place = std::get_if<FieldPlace>(&ctx[base])) {
                    path.push_back(place->field);
                    base = place->base;
                }
                const bool relative = std::ranges::find(fields, base) != fields.end();
                auto target = member.target;
                if (relative) {
                    target = ctx.field_place(id, base);
                    for (auto field : std::views::reverse(path))
                        target = ctx.field_place(target, field);
                }
                const bool exported = decl->exported && !member.private_module;
                local.bindings.emplace_back(member.name, target, member.declaration, std::nullopt, false,
                    exported ? std::nullopt : local.composite_module);
                expanded_names.insert(member.name);
                expansion.push_back({member.name, relative, exported});
            }
            const auto& syntax = parsent[*std::get<parser::Let>(parsent[decl->target].as).type].as;
            if (trace && form_definitions.empty() &&
                (std::holds_alternative<parser::Name>(syntax) ||
                 std::holds_alternative<parser::Path>(syntax)))
                trace->member_expansions.insert_or_assign(location.begin, std::move(expansion));
        }
    }
    std::stable_partition(local.bindings.begin(), local.bindings.end(), [&](const Binding& binding) {
        return !expanded_names.contains(binding.name);
    });
    if (block.tail)
        return invalid(parsent[*block.tail].span);
    return regions;
}
} // namespace islang
