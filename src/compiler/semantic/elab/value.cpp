#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"

namespace islang {
EntRef Elaborator::read_value(EntRef use) {
    // Binding preserves the region identity. Only a value use requests a read.
    if (auto region = ctx.region_of(use.id))
        use.id = ctx.add(Expr{region->type, Read{use.id}});
    return use;
}

EntRef Elaborator::stage_value(EntRef value, SemTree& program) {
    auto type = ctx.type_of_value(value.id);
    if (!type || ctx.is_literal(value.id) || *type == Compctx::never_type)
        return value;
    value = read_value(value);
    if (*type == Compctx::unit) {
        program.statements.emplace_back(DoStmt{value});
        return {Compctx::unit, value.span};
    }
    auto stored = ctx.add(Region{*type, RegionAccess::immutable, value});
    declare_region(program, {stored, value.span}, value);
    return read_value({stored, value.span});
}

Result<EntRef> Elaborator::runtime_value(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                         std::optional<CompentRef> expected) {
    const auto& node = parsent[ref];
    const bool sum = expected && has_type<SumType>(ctx[*expected]);
    const auto* group = std::get_if<parser::Group>(&node.as);
    const auto* block = std::get_if<parser::Scope>(&node.as);
    if (sum && !(group && group->inner) && !(block && !block->comptime_bindings) &&
        !std::holds_alternative<parser::Conditional>(node.as) &&
        !std::holds_alternative<parser::Match>(node.as))
        return runtime_sum_value(ref, env, *expected);
    if (auto literal = std::get_if<parser::Literal>(&node.as)) {
        auto result = elaborate_literal(*literal, node.span, expected);
        if (!result)
            return result.error();
        record(node.span, *result, OccurrenceRole::expression);
        return EntRef{*result, node.span};
    }
    if (auto init = std::get_if<parser::ArrayInit>(&node.as)) {
        auto result = elaborate_array_init(*init, env, node.span, expected);
        if (!result)
            return result.error();
        record(node.span, *result, OccurrenceRole::expression);
        return EntRef{*result, node.span};
    }
    auto compound = [&]() -> std::optional<Result<CompentRef>> {
        if (expected) {
            if (auto block = std::get_if<parser::Scope>(&node.as); block && !block->comptime_bindings) {
                semantic::LexicalScope local{&env};
                std::optional<CompentRef> scoped_compent;
                auto scope = body(*block, local, nullptr, expected,
                                  block->in_bindings ? &scoped_compent : nullptr);
                if (!scope)
                    return scope.error();
                if (scoped_compent) {
                    if (trace)
                        trace->scoped_compents.emplace(node.span.begin, node.span.end);
                    return *scoped_compent;
                }
                auto id = ctx.add(Scope{std::move(scope).value()});
                record(node.span, id, OccurrenceRole::definition);
                return id;
            }
            if (auto branch = std::get_if<parser::Conditional>(&node.as))
                return conditional(*branch, env, node.span, expected);
        }
        if (auto match = std::get_if<parser::Match>(&node.as))
            return elaborate_match(*match, env, node.span, expected);
        if (auto tuple = std::get_if<parser::Tuple>(&node.as))
            return elaborate_tuple(*tuple, env, expected);
        if (auto structure = std::get_if<parser::BracedInit>(&node.as))
            return elaborate_braced_init(*structure, env, expected);
        return {};
    }();
    if (compound) {
        if (!*compound)
            return compound->error();
        auto id = **compound;
        if (isvm::value_representation(id, ctx) == ValueType::unavailable)
            return Diag{DiagId::invalid_operation, node.span,
                        "expected runtime value, found " + ctx.describe_compent(id)};
        record(node.span, id, OccurrenceRole::expression);
        EntRef value{id, node.span};
        return sum ? inject_sum(value, *expected) : Result<EntRef>{value};
    }
    if (group && group->inner) {
        auto result = runtime_value(*group->inner, env, expected);
        if (result)
            record(node.span, result->id, OccurrenceRole::expression);
        return result;
    }

    auto value = resolve_compent(ref, env);
    if (!value)
        return value.error();
    if (const auto* fn = std::get_if<Fn>(&ctx[value->id]); fn && fn->stub)
        return Diag{DiagId::invalid_operation, value->span, "cannot use a fn stub as a runtime value without an implementation"};
    if (isvm::value_representation((*value).id, ctx) == ValueType::unavailable)
        return Diag{DiagId::invalid_operation, parsent[ref].span,
                    "expected runtime value, found " + ctx.describe_compent(value->id)};
    return read_value(*value);
}
} // namespace islang
