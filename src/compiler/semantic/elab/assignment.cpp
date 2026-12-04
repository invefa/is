#include "elaborator.hpp"

namespace islang {
Status Elaborator::elaborate_assignment(const parser::Assignment& assign,
    const semantic::LexicalScope& env, SemTree& scope, bool temporary, bool yields_value) {
    auto lhs = resolve_compent(assign.lhs, env);
    if (!lhs)
        return lhs.error();
    auto target = ctx.place_of(lhs->id);
    if (!target)
        return Diag{DiagId::invalid_operation, lhs->span, "assignment requires a region"};
    const auto expected_type = ctx.type_of_value(lhs->id);
    if (!expected_type)
        return Diag{DiagId::invalid_operation, lhs->span, "cannot assign to a region without storage"};
    const auto root = target->root;
    auto receiver = env.construction_subject();
    // A region produced during compile-time construction can be used by an
    // escaping assignment without admitting it into the caller's scope.
    bool local_region = temporary && root != receiver &&
                        std::holds_alternative<Region>(ctx[root]) &&
                        !ctx.region_of(root)->is_static && !region_adopted(root) &&
                        !space_owned_regions.contains(root);
    SemTree local{{}, {}, {}, Compctx::unit};
    auto& program = local_region ? local : scope;
    if (local_region) {
        auto initial = ctx.region_of(root)->initial;
        declare_region(program, EntRef{root, lhs->span}, initial);
    }
    if (assign.field_initializer && (!receiver || root != receiver))
        return Diag{DiagId::invalid_initializer, lhs->span,
                    "initializer requires a field of the current instance"};
    auto op = binary_op(assign.compound);
    auto rhs = runtime_value(assign.rhs, env,
                             op && shifting(*op) ? std::nullopt : expected_type);
    if (!rhs)
        return rhs.error();
    auto initializing = receiver && root == receiver &&
        has_type<Struct>(ctx[*ctx.type_of_value(*receiver)]);
    const Span span{lhs->span.begin, rhs->span.end};
    if (op) {
        if (initializing)
            return Diag{DiagId::invalid_operation, lhs->span,
                        "compound update requires a writable, initialized region"};
        auto change = update(*lhs, *rhs, *op, false, assign.location);
        if (!change)
            return change.error();
        record(span, *change, OccurrenceRole::expression);
        if (yields_value)
            program.tail = EntRef{*change, span};
        else
            program.statements.emplace_back(DoStmt{{*change, span}});
    } else {
        const auto source_type = ctx.type_of_value(rhs->id);
        if (!source_type)
            return Diag{DiagId::expected_type, rhs->span, "assignment source has no value type"};
        if (expected_type != source_type)
            return type_mismatch(rhs->span, "assignment type mismatch", *expected_type, *source_type);
        Assign write{*lhs, *rhs, initializing};
        if (yields_value)
            program.tail = EntRef{ctx.add(Expr{*expected_type, write}), span};
        else
            program.statements.emplace_back(write);
    }
    if (yields_value)
        program.result = *expected_type;

    if (local_region) {
        if (yields_value) {
            scope.result = local.result;
            auto value = ctx.add(Expr{scope.result, AssignmentExpr{std::move(local)}});
            scope.tail = EntRef{value, span};
        } else {
            auto value = ctx.add(Scope{std::move(local)});
            scope.statements.emplace_back(DoStmt{{value, span}});
        }
    }
    return std::monostate{};
}

Result<CompentRef> Elaborator::assignment_value(const parser::Assignment& assign,
    const semantic::LexicalScope& env, bool temporary) {
    SemTree steps{{}, {}, {}, Compctx::unit};
    if (auto status = elaborate_assignment(assign, env, steps, temporary, true); !status)
        return status.error();
    return steps.tail->id;
}
} // namespace islang
