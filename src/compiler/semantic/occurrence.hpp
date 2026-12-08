#pragma once
#include "compent_ref.hpp"
#include "base/value.hpp"
#include "compiler/lexer/location.hpp"
#include "compiler/syntax/highlight.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace islang {
namespace parser {
enum class ParsentRef : std::size_t;
}

enum class OccurrenceRole { binding, parameter, member, reference, expression, definition };

struct Occurrence {
    Span           range;
    CompentRef     compent;
    OccurrenceRole role;
    std::optional<Span> declaration;
    bool           instantiated{};
    bool           colorable{true};
};

using Occurrences = std::vector<Occurrence>;

using EvalValue = std::variant<std::monostate, Number, bool, std::string>;
// A null value marks a site whose repeated evaluations produced different results.
using Evaluations = std::map<CompentRef, std::optional<EvalValue>>;

enum class EnumPayload { unit, single, tuple, structure };

struct EnumCall {
    CompentRef variant;
    EnumPayload payload;
};

struct EnumCallSite {
    bool saw_variant{};
    bool saw_function{};
    std::optional<EnumCall> selection;
};

struct SemanticTrace {
    Occurrences occurrences;
    Evaluations evaluations;
    std::map<std::pair<std::size_t, std::size_t>, std::string> type_paths;
    enum class SelectorKind { member, lexical, enum_variant };
    struct DotSelection {
        SelectorKind kind;
        std::optional<std::int64_t> tuple_position{};
    };
    std::map<parser::ParsentRef, DotSelection> dot_selections;
    // A known positional struct initializer may still depend on a form argument.
    std::map<parser::ParsentRef, std::optional<CompentRef>> positional_structs;
    std::set<parser::ParsentRef> bitwise_lists;
    std::set<parser::ParsentRef> array_key_lists;
    std::set<parser::ParsentRef> sum_patterns;
    // Result entities have fixed values, even if their source spans were evaluated repeatedly.
    std::set<CompentRef> materialized_values;
    std::set<std::pair<std::size_t, std::size_t>> scoped_compents;
    std::set<std::pair<std::size_t, std::size_t>> unused_scoped_regions;
    std::set<std::pair<std::size_t, std::size_t>> used_scoped_regions;
    Occurrences pattern_fields;
    struct FormCall {
        Span range;
        Span callee;
        std::optional<CompentRef> result;
        bool non_hygienic{};
        std::vector<std::string> published;
        std::size_t statements{};
        bool transfers_control{};
    };
    std::vector<FormCall> form_calls;
    // A null style means applications requested conflicting colors at this range.
    std::map<std::pair<std::size_t, std::size_t>, std::optional<Highlight>> contextual_highlights;
    std::map<std::pair<std::size_t, std::size_t>, std::vector<parser::ParsentRef>> lexical_fragments;
    struct RedirectedBindings {
        Span scope;
        std::vector<std::pair<std::string, CompentRef>> names;
    };
    std::vector<RedirectedBindings> redirected_bindings;
    struct ExternalCall {
        parser::ParsentRef callee;
        std::vector<parser::ParsentRef> arguments;
        bool form;
    };
    // A source site can use different application forms across instantiations.
    std::map<std::pair<std::size_t, std::size_t>, std::optional<ExternalCall>> external_calls;
    std::map<std::pair<std::size_t, std::size_t>, std::vector<parser::ParsentRef>> routed_arguments;
    std::map<std::pair<std::size_t, std::size_t>, std::optional<std::size_t>> implicit_form_arguments;
    std::set<std::pair<std::size_t, std::size_t>> named_overloads;
    struct OverloadCall {
        CompentRef symbol;
        CompentRef selected;
        bool function;
        std::optional<CompentRef> implementation{};
        bool operator==(const OverloadCall&) const = default;
    };
    std::map<std::pair<std::size_t, std::size_t>, std::vector<OverloadCall>> overload_calls;
    std::set<std::pair<std::size_t, std::size_t>> fn_form_calls;
    struct ListExpansion {
        std::optional<CompentRef> runtime_type;
        std::vector<std::string> names;
        bool operator==(const ListExpansion&) const = default;
    };
    struct ForwardedMember {
        std::string name;
        bool relative;
        bool exported;
    };
    std::map<std::size_t, std::vector<ForwardedMember>> member_expansions;
    struct FieldExpansion {
        std::string type;
        std::vector<std::string> fields;
    };
    using Expansion = std::variant<std::monostate, ListExpansion, FieldExpansion>;
    // A recognized expansion may lack a plan when its shape depends on an application.
    std::map<parser::ParsentRef, Expansion> expansions;
    std::map<std::pair<std::size_t, std::size_t>, EnumCallSite> enum_calls;
    std::map<std::pair<std::size_t, std::size_t>, unsigned> probes;
};

enum ProbeState : unsigned { checked = 1, skipped = 2, missing_member = 4, missing_field = 8 };
} // namespace islang
