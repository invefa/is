#pragma once
#include "compent_ref.hpp"
#include "base/value.hpp"
#include "compiler/lexer/location.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace islang {
enum class OccurrenceRole { binding, parameter, member, reference, expression, definition };

struct Occurrence {
    Span           range;
    CompentRef     compent;
    OccurrenceRole role;
    std::optional<Span> declaration;
    bool           instantiated{};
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
    std::set<std::pair<std::size_t, std::size_t>> lexical_selectors;
    // Result entities have fixed values, even if their source spans were evaluated repeatedly.
    std::set<CompentRef> materialized_values;
    std::set<std::pair<std::size_t, std::size_t>> scoped_compents;
    std::set<std::pair<std::size_t, std::size_t>> unused_scoped_regions;
    std::set<std::pair<std::size_t, std::size_t>> used_scoped_regions;
    Occurrences pattern_fields;
    std::set<std::pair<std::size_t, std::size_t>> boundary_expansions;
    struct ListExpansion {
        std::optional<CompentRef> runtime_type;
        std::vector<std::string> names;
        bool operator==(const ListExpansion&) const = default;
    };
    std::map<std::pair<std::size_t, std::size_t>, std::optional<ListExpansion>> list_expansions;
    std::map<std::size_t, std::vector<std::pair<std::string, bool>>> member_expansions;
    struct FieldExpansion {
        std::string type;
        std::vector<std::string> fields;
    };
    std::map<std::size_t, FieldExpansion> field_expansions;
    std::map<std::pair<std::size_t, std::size_t>, EnumCallSite> enum_calls;
    std::map<std::pair<std::size_t, std::size_t>, unsigned> probes;
};

enum ProbeState : unsigned { checked = 1, skipped = 2, missing_member = 4, missing_field = 8 };
} // namespace islang
