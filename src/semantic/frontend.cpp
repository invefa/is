#include "frontend.hpp"
#include "syntax/lexer.hpp"
#include "project/project.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <utility>
#include <string>
#include <vector>

namespace islang {
namespace {
class Frontend {
    Lexer lexer;
    Token token;
    std::vector<Entity> entities{{Kind::i32}};
    std::map<std::int32_t, Id> integers;
    Bindings globals;

    Projector projection;

    SourceSpan span() const { return token.span; }

    static Diagnostic fail(DiagnosticCode code, SourceSpan location, std::string message) {
        return {code, location, std::move(message)};
    }

    bool take(std::string_view word) {
        if (token.text != word) return false;
        token = lexer.next();
        return true;
    }
    Status require(std::string_view word) {
        if (take(word)) return std::monostate{};
        return fail(DiagnosticCode::expected_token, span(), "expected '" + std::string(word) + "'");
    }
    Result<std::string> name() {
        if (token.kind != TokenKind::word || token.text == "let" || token.text == "mut" ||
            token.text == "use" || token.text == "struct")
            return fail(DiagnosticCode::expected_name, span(), "expected identifier");
        std::string result(token.text);
        token = lexer.next();
        return result;
    }

    Id add(Entity entity) {
        entities.push_back(std::move(entity));
        return entities.size() - 1;
    }
    static std::optional<Id> find(const Bindings& bindings, std::string_view key) {
        for (const auto& [label, id] : bindings)
            if (label == key) return id;
        return {};
    }

    Result<Id> reference(const Bindings& local) {
        auto location = span();
        auto key = name();
        if (!key) return key.error();
        auto id = find(local, *key);
        if (!id) id = find(globals, *key);
        if (!id && *key == "i32") id = 0;
        if (!id) return fail(DiagnosticCode::unknown_name, location, "unknown name '" + *key + "'");
        while (take("::")) {
            location = span();
            key = name();
            if (!key) return key.error();
            id = find(entities[*id].members, *key);
            if (!id) return fail(DiagnosticCode::unknown_member, location, "unknown member '" + *key + "'");
        }
        return *id;
    }

    Result<Id> atom(const Bindings& local) {
        if (token.kind != TokenKind::digits && token.text != "-") return reference(local);
        auto location = span();
        bool negative = take("-");
        std::string spelling = negative ? "-" : "";
        spelling += token.text;
        std::int32_t value{};
        auto end = spelling.data() + spelling.size();
        auto parsed = std::from_chars(spelling.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return fail(DiagnosticCode::invalid_literal, {location.begin, token.span.end}, "invalid i32 literal");
        token = lexer.next();
        auto [entry, fresh] = integers.try_emplace(value);
        if (fresh) entry->second = add({Kind::integer, value});
        return entry->second;
    }

    Result<Id> primary(const Bindings& local) {
        if (!take("(")) return atom(local);
        auto value = expression(local);
        if (!value) return value.error();
        if (auto close = require(")"); !close) return close.error();
        return value;
    }

    bool is_i32_value(Id id) const {
        const auto& entity = entities[id];
        return entity.kind == Kind::integer || entity.kind == Kind::binary ||
               (entity.kind == Kind::region && entity.type == 0);
    }

    Result<Id> expression(const Bindings& local, int minimum = 1) {
        auto begin = span();
        auto lhs = primary(local);
        if (!lhs) return lhs.error();
        for (;;) {
            BinaryOp op;
            int precedence;
            if (token.text == "+") { op = BinaryOp::add; precedence = 1; }
            else if (token.text == "-") { op = BinaryOp::subtract; precedence = 1; }
            else if (token.text == "*") { op = BinaryOp::multiply; precedence = 2; }
            else if (token.text == "/") { op = BinaryOp::divide; precedence = 2; }
            else break;
            if (precedence < minimum) break;
            auto location = span();
            token = lexer.next();
            auto right = span();
            auto rhs = expression(local, precedence + 1);
            if (!rhs) return rhs.error();
            for (auto operand : {ValueUse{*lhs, begin}, ValueUse{*rhs, right}}) {
                if (!is_i32_value(operand.id))
                    return fail(DiagnosticCode::invalid_operation, operand.span, "expected i32 operand");
            }
            Entity result{Kind::binary};
            result.binary = BinaryExpr{op, location, {*lhs, begin}, {*rhs, right}};
            lhs = add(std::move(result));
        }
        return lhs;
    }

    Result<Id> region(const Bindings& local, bool field) {
        Entity result{Kind::region};
        result.writable = take("mut");
        if (auto colon = require(":"); !colon) return colon.error();
        auto location = span();
        auto type = reference(local);
        if (!type) return type.error();
        result.type = *type;
        auto kind = entities[*type].kind;
        if (kind != Kind::i32 && kind != Kind::structure)
            return fail(DiagnosticCode::expected_type, location, "expected type");
        if (take("=")) {
            location = span();
            auto initial = field ? atom(local) : expression(local);
            if (!initial) return initial.error();
            result.initial = *initial;
            if (field && (*type != 0 || entities[*initial].kind != Kind::integer))
                return fail(DiagnosticCode::invalid_initializer, location, "only i32 constant initializers are supported");
            if (!field && (*type != 0 || !is_i32_value(*initial)))
                return fail(DiagnosticCode::invalid_initializer, location, "expected i32 initializer");
        }
        return add(std::move(result));
    }

    bool equivalent(const Entity& a, const Entity& b) const {
        if (a.fields.size() != b.fields.size() || a.members.size() != b.members.size()) return false;
        for (Id i = 0; i < a.fields.size(); ++i) {
            const auto& x = entities[a.fields[i]];
            const auto& y = entities[b.fields[i]];
            if (x.type != y.type || x.writable != y.writable || x.initial != y.initial) return false;
        }
        for (Id i = 0; i < a.members.size(); ++i) {
            auto [label, target] = a.members[i];
            auto field = std::find(a.fields.begin(), a.fields.end(), target);
            if (field != a.fields.end()) target = b.fields[field - a.fields.begin()];
            if (label != b.members[i].first || target != b.members[i].second) return false;
        }
        return true;
    }

    Result<Id> structure() {
        if (auto open = require("{"); !open) return open.error();
        Entity result{Kind::structure};
        auto first = entities.size();
        while (!take("}")) {
            if (auto item = declaration(result.members, &result.fields); !item) return item.error();
        }
        for (Id id = 0; id < first; ++id) {
            if (entities[id].kind == Kind::structure && equivalent(entities[id], result))
                return id;
        }
        return add(std::move(result));
    }

    Status declaration(Bindings& bindings, std::vector<Id>* fields, bool runtime = false) {
        auto location = span();
        std::optional<std::string> label;
        if (take("use")) {
            auto label_span = span();
            auto key = name();
            if (!key) return key.error();
            label = *key;
            if (find(bindings, *label))
                return fail(DiagnosticCode::duplicate_binding, label_span, "duplicate binding '" + *label + "'");
            if (auto eq = require("="); !eq) return eq.error();
        } else if (token.text != "let") {
            return fail(DiagnosticCode::expected_token, span(), "expected use or let");
        }
        bool constructs_region = take("let");
        auto target = [&]() -> Result<Id> {
            if (constructs_region) return region(bindings, fields != nullptr);
            if (!fields && take("struct")) return structure();
            return fields ? atom(bindings) : expression(bindings);
        }();
        if (!target) return target.error();
        if (auto end = require(";"); !end) return end.error();
        if (constructs_region && fields) fields->push_back(*target);
        if (constructs_region && runtime) {
            if (auto error = projection.declare_region(*target, entities, location)) return *error;
        }
        if (label) bindings.emplace_back(std::move(*label), *target);
        return std::monostate{};
    }

public:
    explicit Frontend(std::string_view input) : lexer(input), token(lexer.next()) {}

    Result<Program> compile() {
        bool braced = take("{");
        bool tail = false;
        while (token.kind != TokenKind::end && !(braced && token.text == "}")) {
            if (token.text == "let" || token.text == "use") {
                if (auto item = declaration(globals, nullptr, true); !item) return item.error();
                continue;
            }
            auto location = span();
            auto lhs = expression(globals);
            if (!lhs) return lhs.error();
            if (take("=")) {
                auto rhs_span = span();
                auto rhs = expression(globals);
                if (!rhs) return rhs.error();
                if (auto error = projection.value({*rhs, rhs_span}, entities)) return *error;
                if (auto error = projection.write(*lhs, entities, location)) return *error;
                if (auto end = require(";"); !end) return end.error();
            } else {
                if (auto error = projection.value({*lhs, location}, entities)) return *error;
                if (!take(";")) {
                    tail = true;
                    break;
                }
                projection.discard(location);
            }
        }
        auto end = span();
        if (braced) {
            if (auto close = require("}"); !close) return close.error();
        }
        if (token.kind != TokenKind::end)
            return fail(DiagnosticCode::expected_token, span(), "unexpected token after result");
        return projection.finish(tail, end);
    }

    std::optional<Diagnostic> run(std::ostream& output) {
        while (token.kind != TokenKind::end) {
            if (auto item = declaration(globals, nullptr); !item) return item.error();
        }
        for (const auto& [key, id] : globals) {
            output << key << " = #" << id;
            if (entities[id].kind == Kind::structure)
                output << " struct fields=" << entities[id].fields.size();
            output << '\n';
        }
        return {};
    }
};
}
Result<Program> compile(std::string_view source) {
    return Frontend(source).compile();
}
std::optional<Diagnostic> inspect(std::string_view source, std::ostream& output) {
    return Frontend(source).run(output);
}
}
