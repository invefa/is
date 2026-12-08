#pragma once
#include "compent_ref.hpp"
#include "base/control.hpp"
#include "compiler/lexer/location.hpp"
#include <map>
#include <memory>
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
    bool generated_name{};
    std::optional<std::size_t> private_module{};

    bool operator==(const Binding& other) const {
        return name == other.name && target == other.target;
    }
};

using Bindings = std::vector<Binding>;
using ConceptMembers = std::map<std::pair<CompentRef, std::string>, Binding>;
const Binding* find_binding(const Bindings& bindings, std::string_view key);
std::optional<CompentRef> lookup(const Bindings& bindings, std::string_view key);

namespace semantic {
struct UnavailableReference {
    Span span;
};

struct ReferenceProbe {
    ConceptMembers* members{};
    std::optional<UnavailableReference> unavailable{};
    bool allow_missing_name{};
};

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
    bool                      ignored{};
};

struct ReferenceContext {
    ReferenceProbe*       probe{};
    bool                  definition_boundary{};
    const ConceptMembers* guaranteed_members{};
};

struct LexicalScope {
    const LexicalScope*              parent{};
    Bindings                  bindings;
    ExitTarget*               exit_target{};
    std::optional<CompentRef> construction;
    bool                      unreachable{};
    ReferenceContext          references;
    bool                      name_boundary{};
    const LexicalScope*       form_caller{};
    std::optional<std::size_t> composite_module{};
    bool defer_boundary{};
    ReferenceProbe* reference_probe() const;
    const Binding* guaranteed_member(CompentRef owner, std::string_view name) const;
    std::optional<CompentRef> construction_subject() const;
    const Binding* resolve(std::string_view key) const;
    const LexicalScope* form_call() const;
    std::shared_ptr<const Bindings> capture_form_call() const;
    const Binding* resolve_at_form_call(std::string_view key) const;
    Bindings capture() const;
};

} // namespace semantic
} // namespace islang
