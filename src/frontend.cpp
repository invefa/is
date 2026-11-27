#include "frontend.hpp"
#include "lexer.hpp"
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
using Id = std::size_t;
using Bindings = std::vector<std::pair<std::string, Id>>;
enum class Kind { i32, integer, region, structure };

struct Entity {
    Kind kind;
    std::int32_t value{};
    Id type{};
    bool writable{};
    std::optional<Id> initial;
    std::vector<Id> fields;
    Bindings members;
};

class Frontend {
    Lexer lexer;
    Token token;
    std::vector<Entity> entities{{Kind::i32}};
    std::map<std::int32_t, Id> integers;
    Bindings globals;

    std::optional<Diagnostic> diagnostic;

    SourceSpan span() const { return token.span; }

    std::nullopt_t fail(DiagnosticCode code, SourceSpan location, std::string message) {
        diagnostic.emplace(code, location, std::move(message));
        return std::nullopt;
    }

    bool take(std::string_view word) {
        if (token.text != word) return false;
        token = lexer.next();
        return true;
    }
    bool require(std::string_view word) {
        if (take(word)) return true;
        fail(DiagnosticCode::expected_token, span(), "expected '" + std::string(word) + "'");
        return false;
    }
    std::optional<std::string> name() {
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

    std::optional<Id> reference(const Bindings& local) {
        auto location = span();
        auto key = name();
        if (!key) return {};
        auto id = find(local, *key);
        if (!id) id = find(globals, *key);
        if (!id && *key == "i32") id = 0;
        if (!id) return fail(DiagnosticCode::unknown_name, location, "unknown name '" + *key + "'");
        while (take("::")) {
            location = span();
            key = name();
            if (!key) return {};
            id = find(entities[*id].members, *key);
            if (!id) return fail(DiagnosticCode::unknown_member, location, "unknown member '" + *key + "'");
        }
        return id;
    }

    std::optional<Id> atom(const Bindings& local) {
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

    std::optional<Id> region(const Bindings& local) {
        Entity result{Kind::region};
        result.writable = take("mut");
        if (!require(":")) return {};
        auto location = span();
        auto type = reference(local);
        if (!type) return {};
        result.type = *type;
        auto kind = entities[*type].kind;
        if (kind != Kind::i32 && kind != Kind::structure)
            return fail(DiagnosticCode::expected_type, location, "expected type");
        if (take("=")) {
            location = span();
            result.initial = atom(local);
            if (!result.initial) return {};
            if (*type != 0 || entities[*result.initial].kind != Kind::integer)
                return fail(DiagnosticCode::invalid_initializer, location, "only i32 constant initializers are supported");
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

    std::optional<Id> structure() {
        if (!require("{")) return {};
        Entity result{Kind::structure};
        auto first = entities.size();
        while (!take("}")) {
            if (!declaration(result.members, &result.fields)) return {};
        }
        for (Id id = 0; id < first; ++id) {
            if (entities[id].kind == Kind::structure && equivalent(entities[id], result))
                return id;
        }
        return add(std::move(result));
    }

    bool declaration(Bindings& bindings, std::vector<Id>* fields) {
        std::optional<std::string> label;
        if (take("use")) {
            auto location = span();
            label = name();
            if (!label) return false;
            if (find(bindings, *label)) {
                fail(DiagnosticCode::duplicate_binding, location, "duplicate binding '" + *label + "'");
                return false;
            }
            if (!require("=")) return false;
        } else if (token.text != "let") {
            fail(DiagnosticCode::expected_token, span(), "expected use or let");
            return false;
        }
        std::optional<Id> id;
        bool constructs_region = take("let");
        if (constructs_region) {
            id = region(bindings);
        } else if (!fields && take("struct")) {
            id = structure();
        } else {
            id = atom(bindings);
        }
        if (!id || !require(";")) return false;
        if (fields && constructs_region) fields->push_back(*id);
        if (label) bindings.emplace_back(std::move(*label), *id);
        return true;
    }

public:
    explicit Frontend(std::string_view input) : lexer(input), token(lexer.next()) {}
    std::optional<Diagnostic> run(std::ostream& output) {
        while (token.kind != TokenKind::end) {
            if (!declaration(globals, nullptr)) return std::move(diagnostic);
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
std::optional<Diagnostic> inspect(std::string_view source, std::ostream& output) {
    return Frontend(source).run(output);
}
}
