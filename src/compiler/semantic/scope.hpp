#pragma once
#include "compent_ref.hpp"
#include "base/control.hpp"
#include "compiler/lexer/location.hpp"
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace islang {
struct Binding {
    std::string         name;
    CompentRef          target;
    std::optional<Span> declaration{};

    std::optional<CompentRef> retained_name{};

    bool operator==(const Binding& other) const {
        return name == other.name && target == other.target;
    }
};

using Bindings = std::vector<Binding>;
using ConceptMembers = std::map<std::pair<CompentRef, std::string>, Binding>;
const Binding* find_binding(const Bindings& bindings, std::string_view key);
std::optional<CompentRef> lookup(const Bindings& bindings, std::string_view key);

namespace semantic {
struct ExitTarget {
    ExitKind                  kind;
    ExitId                    id;
    std::optional<CompentRef> type;
    bool                      used{};
    std::optional<Span>       first_result;
    std::optional<CompentRef> expected;
    std::optional<CompentRef> label{};
    std::optional<Span>       label_span{};
    bool                      comptime{};
};

struct Scope {
    const Scope*              parent{};
    Bindings                  bindings;
    ExitTarget*               exit_target{};
    std::optional<CompentRef> construction;
    bool                      unreachable{};
    std::optional<CompentRef> construction_subject() const;
    const Binding* resolve(std::string_view key) const;
    Bindings capture() const;
};

} // namespace semantic
} // namespace islang
