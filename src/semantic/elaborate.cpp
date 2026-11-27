#include "elaborate.hpp"
#include "syntax/parser.hpp"
#include <charconv>

namespace islang {
namespace {
class Elaborator {
    Parser parser;
    Entities& entities;
    Result<EntityId> reference(const Environment& local) {
        auto location = parser.span();
        auto key = parser.name();
        if (!key) return key.error();
        auto id = local.resolve(*key);
        if (!id) return parser.fail(DiagnosticCode::unknown_name, location, "unknown name '" + *key + "'");
        while (parser.take("::")) {
            location = parser.span();
            key = parser.name();
            if (!key) return key.error();
            auto structure = std::get_if<Structure>(&entities[*id]);
            id = structure ? lookup(structure->members, *key) : std::nullopt;
            if (!id) return parser.fail(DiagnosticCode::unknown_member, location, "unknown member '" + *key + "'");
        }
        return *id;
    }

    Result<EntityId> atom(const Environment& local) {
        if (parser.token.kind != TokenKind::digits && parser.token.text != "-") return reference(local);
        auto location = parser.span();
        bool negative = parser.take("-");
        std::string spelling = negative ? "-" : "";
        spelling += parser.token.text;
        std::int32_t value{};
        auto end = spelling.data() + spelling.size();
        auto parsed = std::from_chars(spelling.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return parser.fail(DiagnosticCode::invalid_literal, {location.begin, parser.token.span.end}, "invalid i32 literal");
        parser.advance();
        return entities.integer(value);
    }

    Result<EntityId> primary(const Environment& local) {
        if (parser.take("{")) return block(local);
        if (!parser.take("(")) return atom(local);
        if (parser.take(")")) return Entities::unit;
        auto value = expression(local);
        if (!value) return value.error();
        if (auto close = parser.require(")"); !close) return close.error();
        return value;
    }

    Result<EntityId> expression(const Environment& local, int minimum = 1) {
        auto begin = parser.span();
        auto lhs = primary(local);
        if (!lhs) return lhs.error();
        for (;;) {
            BinaryOp op;
            int precedence;
            if (parser.token.text == "+") { op = BinaryOp::add; precedence = 1; }
            else if (parser.token.text == "-") { op = BinaryOp::subtract; precedence = 1; }
            else if (parser.token.text == "*") { op = BinaryOp::multiply; precedence = 2; }
            else if (parser.token.text == "/") { op = BinaryOp::divide; precedence = 2; }
            else break;
            if (precedence < minimum) break;
            auto location = parser.span();
            parser.advance();
            auto right = parser.span();
            auto rhs = expression(local, precedence + 1);
            if (!rhs) return rhs.error();
            for (auto operand : {ValueUse{*lhs, begin}, ValueUse{*rhs, right}}) {
                if (entities.value_kind(operand.id) != ValueKind::i32)
                    return parser.fail(DiagnosticCode::invalid_operation, operand.span, "expected i32 operand");
            }
            lhs = entities.add(BinaryExpr{op, location, {*lhs, begin}, {*rhs, right}});
        }
        return lhs;
    }

    Result<EntityId> region(const Environment& local, bool field) {
        Region result{};
        result.writable = parser.take("mut");
        if (auto colon = parser.require(":"); !colon) return colon.error();
        auto location = parser.span();
        auto type = reference(local);
        if (!type) return type.error();
        result.type = *type;
        const auto& type_entity = entities[*type];
        if (*type != Entities::i32_type && !std::holds_alternative<Structure>(type_entity))
            return parser.fail(DiagnosticCode::expected_type, location, "expected type");
        if (parser.take("=")) {
            location = parser.span();
            auto initial = field ? atom(local) : expression(local);
            if (!initial) return initial.error();
            result.initial = ValueUse{*initial, location};
            if (field && (*type != Entities::i32_type || !std::holds_alternative<std::int32_t>(entities[*initial])))
                return parser.fail(DiagnosticCode::invalid_initializer, location, "only i32 constant initializers are supported");
            if (!field && (*type != Entities::i32_type || entities.value_kind(*initial) != ValueKind::i32))
                return parser.fail(DiagnosticCode::invalid_initializer, location, "expected i32 initializer");
        }
        return entities.add(std::move(result));
    }

    Result<EntityId> structure(const Environment& parent) {
        if (auto open = parser.require("{"); !open) return open.error();
        Environment local{&parent};
        Structure result;
        while (!parser.take("}")) {
            auto item = declaration(local, true);
            if (!item) return item.error();
            if (*item) result.fields.push_back((**item).id);
        }
        result.members = std::move(local.bindings);
        return entities.structure(std::move(result));
    }

    // A binding can name any entity; only a new region has a declaration effect.
    Result<std::optional<ValueUse>> declaration(Environment& local, bool field) {
        auto location = parser.span();
        std::optional<std::string> label;
        if (parser.take("use")) {
            auto where = parser.span();
            auto key = parser.name();
            if (!key) return key.error();
            if (lookup(local.bindings, *key))
                return parser.fail(DiagnosticCode::duplicate_binding, where, "duplicate binding '" + *key + "'");
            label = *key;
            if (auto eq = parser.require("="); !eq) return eq.error();
        } else if (parser.token.text != "let") {
            return parser.fail(DiagnosticCode::expected_token, location, "expected use or let");
        }
        bool creates = parser.take("let");
        auto target = [&]() -> Result<EntityId> {
            if (creates) return region(local, field);
            if (parser.take("struct")) return structure(local);
            return field ? atom(local) : expression(local);
        }();
        if (!target) return target.error();
        if (auto end = parser.require(";"); !end) return end.error();
        if (label) local.bindings.emplace_back(*label, *target);
        std::optional<ValueUse> effect;
        if (creates) effect = ValueUse{*target, location};
        return effect;
    }

    Result<EntityId> block(const Environment& parent) {
        Environment local{&parent};
        auto result = body(local, true);
        if (!result) return result.error();
        if (auto close = parser.require("}"); !close) return close.error();
        return entities.add(std::move(result).value());
    }

public:
    Elaborator(std::string_view source, Entities& store) : parser(source), entities(store) {}
    Result<Scope> body(Environment& local, bool braced) {
        Scope result;
        while (parser.token.kind != TokenKind::end && !(braced && parser.token.text == "}")) {
            if (parser.token.text == "let" || parser.token.text == "use") {
                auto effect = declaration(local, false);
                if (!effect) return effect.error();
                if (*effect) result.statements.emplace_back(Declare{**effect});
                continue;
            }
            auto where = parser.span();
            auto lhs = expression(local);
            if (!lhs) return lhs.error();
            ValueUse use{*lhs, where};
            if (parser.take("=")) {
                if (!std::holds_alternative<Region>(entities[*lhs]))
                    return parser.fail(DiagnosticCode::invalid_operation, where, "assignment requires a region");
                auto right = parser.span();
                auto rhs = expression(local);
                if (!rhs) return rhs.error();
                if (entities.value_kind(*rhs) != ValueKind::i32)
                    return parser.fail(DiagnosticCode::invalid_operation, right, "expected i32 value");
                if (auto end = parser.require(";"); !end) return end.error();
                result.statements.emplace_back(Assign{use, {*rhs, right}});
                continue;
            }
            if (entities.value_kind(*lhs) == ValueKind::unavailable)
                return parser.fail(DiagnosticCode::invalid_operation, where, "expected runtime value");
            if (parser.take(";")) result.statements.emplace_back(Evaluate{use});
            else {
                if (parser.token.kind != TokenKind::end && !(braced && parser.token.text == "}"))
                    return parser.fail(DiagnosticCode::expected_token, parser.span(), "unexpected token after result");
                result.tail = use;
                break;
            }
        }
        return result;
    }
};
}

Result<Module> elaborate(std::string_view source) {
    Module module;
    Environment builtins{nullptr, {{"i32", Entities::i32_type}}};
    Environment root{&builtins};
    auto entry = Elaborator(source, module.entities).body(root, false);
    if (!entry) return entry.error();
    module.entry = std::move(entry).value();
    module.bindings = std::move(root.bindings);
    return module;
}
}
