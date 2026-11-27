#include "elaborate.hpp"
#include <charconv>
#include <set>

namespace islang {
namespace {
class Elaborator {
    const syntax::Tree& tree;
    Entities& entities;
    std::set<EntityId> owned;

    Result<EntityId> path(const syntax::Path& path, const Environment& env) {
        const auto& first = path.names.front();
        auto target = env.resolve(first.text);
        if (!target) return Diagnostic{DiagnosticCode::unknown_name, first.span, "unknown name '" + first.text + "'"};
        for (std::size_t i = 1; i < path.names.size(); ++i) {
            const auto& name = path.names[i];
            auto type = std::get_if<Structure>(&entities[*target]);
            target = type ? lookup(type->members, name.text) : std::nullopt;
            if (!target) return Diagnostic{DiagnosticCode::unknown_member, name.span, "unknown member '" + name.text + "'"};
        }
        return *target;
    }

    Result<ValueUse> use(syntax::Ref ref, const Environment& env) {
        auto id = entity(tree[ref], env);
        if (!id) return id.error();
        return ValueUse{*id, tree[ref].span};
    }

    Result<ValueUse> integer_operand(syntax::Ref ref, const Environment& env) {
        auto operand = use(ref, env);
        if (!operand) return operand.error();
        if (entities.value_kind((*operand).id) != ValueKind::i32)
            return Diagnostic{DiagnosticCode::invalid_operation, tree[ref].span, "expected i32 operand"};
        return operand;
    }

    Result<EntityId> entity(const syntax::Node& node, const Environment& env) {
        if (auto number = std::get_if<syntax::Number>(&node.form)) {
            auto& text = number->spelling;
            std::int32_t value{};
            auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
                return Diagnostic{DiagnosticCode::invalid_literal, node.span, "invalid i32 literal"};
            return entities.integer(value);
        }
        if (auto name = std::get_if<syntax::Path>(&node.form)) return path(*name, env);
        if (auto group = std::get_if<syntax::Group>(&node.form)) {
            if (group->inner) return entity(tree[*group->inner], env);
            return Entities::unit;
        }
        if (auto binary = std::get_if<syntax::Binary>(&node.form)) {
            auto lhs = integer_operand(binary->lhs, env);
            if (!lhs) return lhs.error();
            auto rhs = integer_operand(binary->rhs, env);
            if (!rhs) return rhs.error();
            BinaryOp op;
            switch (binary->op) {
            case '+': op = BinaryOp::add; break;
            case '-': op = BinaryOp::subtract; break;
            case '*': op = BinaryOp::multiply; break;
            case '/': op = BinaryOp::divide; break;
            default: return Diagnostic{DiagnosticCode::invalid_operation, binary->location, "unsupported operator"};
            }
            return entities.add(BinaryExpr{op, binary->location, *lhs, *rhs});
        }
        if (auto let = std::get_if<syntax::Let>(&node.form)) {
            std::optional<EntityId> type;
            if (let->type) {
                auto declared = use(*let->type, env);
                if (!declared) return declared.error();
                type = (*declared).id;
                if (*type != Entities::i32_type && !std::holds_alternative<Structure>(entities[*type]))
                    return Diagnostic{DiagnosticCode::expected_type, (*declared).span, "expected type"};
            }
            std::optional<ValueUse> initializer;
            if (let->initial) {
                auto initial = use(*let->initial, env);
                if (!initial) return initial.error();
                if (entities.value_kind((*initial).id) != ValueKind::i32 || (type && *type != Entities::i32_type))
                    return Diagnostic{DiagnosticCode::invalid_initializer, (*initial).span, "expected i32 initializer"};
                type = Entities::i32_type;
                initializer = *initial;
            }
            if (!type) return Diagnostic{DiagnosticCode::expected_type, node.span, "region requires a type or initializer"};
            return entities.add(Region{*type, let->mut, initializer});
        }
        Environment local{&env};
        if (auto block = std::get_if<syntax::Block>(&node.form)) {
            auto scope = body(*block, local);
            if (!scope) return scope.error();
            return entities.add(std::move(scope).value());
        }
        const auto& block = std::get<syntax::Struct>(node.form).body;
        Structure structure;
        for (const auto& item : block.statements) {
            auto decl = std::get_if<syntax::Declaration>(&item);
            if (!decl) return unsupported_member(node.span);
            auto effect = declaration(*decl, local);
            if (!effect) return effect.error();
            if (*effect) {
                auto id = (**effect).id;
                const auto& region = std::get<Region>(entities[id]);
                if (region.initial && !std::holds_alternative<std::int32_t>(entities[region.initial->id]))
                    return Diagnostic{DiagnosticCode::invalid_initializer, region.initial->span, "only i32 constant field initializers are supported"};
                structure.fields.push_back(id);
            }
        }
        if (block.tail) return unsupported_member(tree[*block.tail].span);
        structure.members = std::move(local.bindings);
        return entities.structure(std::move(structure));
    }

    static Diagnostic unsupported_member(SourceSpan span) {
        return {DiagnosticCode::invalid_operation, span, "unsupported struct construction statement"};
    }

    Result<std::optional<ValueUse>> declaration(const syntax::Declaration& decl, Environment& env) {
        if (decl.label && lookup(env.bindings, decl.label->text))
            return Diagnostic{DiagnosticCode::duplicate_binding, decl.label->span, "duplicate binding '" + decl.label->text + "'"};
        auto target = use(decl.target, env);
        if (!target) return target.error();
        auto id = (*target).id;
        if (decl.label) env.bindings.emplace_back(decl.label->text, id);
        std::optional<ValueUse> effect;
        if (std::holds_alternative<Region>(entities[id]) && owned.insert(id).second) effect = *target;
        return effect;
    }

public:
    Elaborator(const syntax::Tree& tree, Entities& entities) : tree(tree), entities(entities) {}
    Result<Scope> body(const syntax::Block& block, Environment& env) {
        Scope scope;
        for (const auto& item : block.statements) {
            if (auto decl = std::get_if<syntax::Declaration>(&item)) {
                auto effect = declaration(*decl, env);
                if (!effect) return effect.error();
                if (*effect) scope.statements.emplace_back(Declare{**effect});
            } else if (auto assign = std::get_if<syntax::Assignment>(&item)) {
                auto lhs = use(assign->lhs, env);
                if (!lhs) return lhs.error();
                if (!std::holds_alternative<Region>(entities[(*lhs).id]))
                    return Diagnostic{DiagnosticCode::invalid_operation, (*lhs).span, "assignment requires a region"};
                auto rhs = integer_operand(assign->rhs, env);
                if (!rhs) return rhs.error();
                scope.statements.emplace_back(Assign{*lhs, *rhs});
            } else {
                auto operand = runtime_value(std::get<syntax::ExpressionStatement>(item).value, env);
                if (!operand) return operand.error();
                scope.statements.emplace_back(Evaluate{*operand});
            }
        }
        if (block.tail) {
            auto tail = runtime_value(*block.tail, env);
            if (!tail) return tail.error();
            scope.tail = *tail;
        }
        return scope;
    }
private:
    Result<ValueUse> runtime_value(syntax::Ref ref, const Environment& env) {
        auto value = use(ref, env);
        if (!value) return value.error();
        if (entities.value_kind((*value).id) == ValueKind::unavailable)
            return Diagnostic{DiagnosticCode::invalid_operation, tree[ref].span, "expected runtime value"};
        return value;
    }
};
}

Result<Module> elaborate(const syntax::Tree& tree) {
    Module module;
    Environment builtins{nullptr, {{"i32", Entities::i32_type}}};
    Environment root{&builtins};
    auto entry = Elaborator(tree, module.entities).body(tree.root, root);
    if (!entry) return entry.error();
    module.entry = std::move(entry).value();
    module.bindings = std::move(root.bindings);
    return module;
}
}
