#include "frontend.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <stdexcept>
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

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool digit(char c) { return c >= '0' && c <= '9'; }

class Frontend {
    std::string_view source;
    std::size_t cursor{}, start{};
    std::string_view token;
    std::vector<Entity> entities{{Kind::i32}};
    std::map<std::int32_t, Id> integers;
    Bindings globals;

    [[noreturn]] void fail(std::string message) const {
        auto prefix = source.substr(0, start);
        auto line = 1 + std::count(prefix.begin(), prefix.end(), '\n');
        auto newline = prefix.rfind('\n');
        auto column = newline == prefix.npos ? start + 1 : start - newline;
        throw std::runtime_error(std::to_string(line) + ":" + std::to_string(column) + ": " + message);
    }

    void advance() {
        for (;;) {
            cursor = source.find_first_not_of(" \t\n\r", cursor);
            if (cursor == source.npos) cursor = source.size();
            if (!source.substr(cursor).starts_with("//")) break;
            cursor = source.find('\n', cursor);
        }
        start = cursor;
        if (cursor < source.size()) {
            char c = source[cursor++];
            if (letter(c)) {
                while (cursor < source.size() && (letter(source[cursor]) || digit(source[cursor]))) ++cursor;
            } else if (digit(c)) {
                while (cursor < source.size() && digit(source[cursor])) ++cursor;
            } else if (c == ':' && cursor < source.size() && source[cursor] == ':') {
                ++cursor;
            }
        }
        token = source.substr(start, cursor - start);
    }

    bool take(std::string_view word) {
        if (token != word) return false;
        advance();
        return true;
    }
    void require(std::string_view word) {
        if (!take(word)) fail("expected '" + std::string(word) + "'");
    }
    std::string name() {
        if (token.empty() || !letter(token.front()) || token == "let" || token == "mut" ||
            token == "use" || token == "struct") fail("expected identifier");
        std::string result(token);
        advance();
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

    Id reference(const Bindings& local) {
        auto key = name();
        auto id = find(local, key);
        if (!id) id = find(globals, key);
        if (!id && key == "i32") id = 0;
        if (!id) fail("unknown name '" + key + "'");
        while (take("::")) {
            key = name();
            id = find(entities[*id].members, key);
            if (!id) fail("unknown member '" + key + "'");
        }
        return *id;
    }

    Id atom(const Bindings& local) {
        if (token.empty() || (!digit(token.front()) && token != "-")) return reference(local);
        bool negative = take("-");
        std::string spelling = negative ? "-" : "";
        spelling += token;
        std::int32_t value{};
        auto end = spelling.data() + spelling.size();
        auto parsed = std::from_chars(spelling.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end) fail("invalid i32 literal");
        advance();
        auto [entry, fresh] = integers.try_emplace(value);
        if (fresh) entry->second = add({Kind::integer, value});
        return entry->second;
    }

    Id region(const Bindings& local) {
        Entity result{Kind::region};
        result.writable = take("mut");
        require(":");
        result.type = reference(local);
        auto kind = entities[result.type].kind;
        if (kind != Kind::i32 && kind != Kind::structure) fail("expected type");
        if (take("=")) {
            result.initial = atom(local);
            if (result.type != 0 || entities[*result.initial].kind != Kind::integer)
                fail("only i32 constant initializers are supported");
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

    Id structure() {
        require("{");
        Entity result{Kind::structure};
        auto first = entities.size();
        while (!take("}")) declaration(result.members, &result.fields);
        for (Id id = 0; id < first; ++id) {
            if (entities[id].kind == Kind::structure && equivalent(entities[id], result))
                return id;
        }
        return add(std::move(result));
    }

    void declaration(Bindings& bindings, std::vector<Id>* fields) {
        std::optional<std::string> label;
        if (take("use")) {
            label = name();
            if (find(bindings, *label)) fail("duplicate binding '" + *label + "'");
            require("=");
        } else if (token != "let") fail("expected use or let");
        Id id;
        if (take("let")) {
            id = region(bindings);
            if (fields) fields->push_back(id);
        } else if (!fields && take("struct")) {
            id = structure();
        } else {
            id = atom(bindings);
        }
        require(";");
        if (label) bindings.emplace_back(std::move(*label), id);
    }

public:
    explicit Frontend(std::string_view input) : source(input) { advance(); }
    void run(std::ostream& output) {
        while (!token.empty()) declaration(globals, nullptr);
        for (const auto& [key, id] : globals) {
            output << key << " = #" << id;
            if (entities[id].kind == Kind::structure)
                output << " struct fields=" << entities[id].fields.size();
            output << '\n';
        }
    }
};
}
void inspect(std::string_view source, std::ostream& output) {
    Frontend(source).run(output);
}
}
