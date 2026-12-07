#pragma once
#include "compent_ref.hpp"
#include "kind.hpp"
#include "compiler/syntax/astnode.hpp"
#include <cstdint>
#include <memory>

namespace islang {
namespace parser { struct Parsent; }
enum class PattOp { any, exact, constraint, capture, either, tuple, pack, array, structure,
                       variant, sum_variant, shape, bindings, array_type, slice_type, pointer_type,
                       region, expr_operation, name_binding, reference, signature, nominal, sum, concept_structure,
                       construction, pattern_structure, span, lexical, place, tuple_type, expression, predicate, scope_body, constscope_result, typed_value, array_value };

struct SpanPattern {
    Number first, last;
    std::uint64_t stride;
    bool descending, inclusive;

    auto operator<=>(const SpanPattern&) const = default;
};

struct LexicalMatcher {
    struct Item {
        std::optional<parser::Lexeme> token;
        std::optional<CompentRef> pattern;
        std::optional<Highlight> highlight;
    };
    std::vector<Item> items;
};

struct Patt {
    struct Field {
        std::string name;
        std::optional<std::size_t> position{};
        Span span{};
    };

    PattOp op;
    std::vector<CompentRef> parts{};
    std::optional<CompentRef> operand{};
    std::optional<parser::Name> capture{};
    std::uint64_t shapes{};
    bool writable{};
    bool optional_access{};
    bool optional_initial{};
    std::optional<Kind> category{};
    // Each field selects the subject for the corresponding entry in parts.
    std::vector<Field> fields{};
    std::optional<Kind> binding_kind{};
    std::vector<std::size_t> gaps{};
    bool unordered{};
    std::vector<std::optional<CompentRef>> tuple_indices{};
    std::string operation{};
    std::optional<parser::Name> reference{};
    std::optional<Span> reference_binding{};
    bool depends_on_capture{};
    std::optional<Kind> signature_kind{};
    std::vector<bool> relations{};
    std::vector<std::size_t> repeats{};
    std::shared_ptr<const parser::Parsent> capture_source{};
    std::size_t identity{};
    std::optional<SpanPattern> span{};
    std::shared_ptr<const LexicalMatcher> lexical{};
    bool capture_exported{true};
    std::optional<parser::Name> rest_capture;

    std::uint64_t category_mask() const {
        return !writable && parts.empty() ? shapes : 0;
    }
};

struct PattKey {
    PattOp op;
    std::vector<std::size_t> parts;
    std::optional<std::pair<bool, std::size_t>> operand;
    std::string capture;
    std::uint64_t shapes;
    bool writable;
    bool optional_access;
    bool optional_initial;
    std::vector<std::pair<std::string, std::optional<std::size_t>>> fields;
    std::optional<Kind> binding_kind;
    std::vector<std::size_t> gaps;
    bool unordered;
    std::vector<std::optional<std::size_t>> tuple_indices;
    std::string operation;
    std::string reference;
    std::optional<Kind> signature_kind;
    std::vector<bool> relations;
    std::vector<std::size_t> repeats;
    std::optional<SpanPattern> span;
    std::vector<std::pair<std::string, std::optional<std::size_t>>> lexical;

    bool capture_exported;
    std::string rest_capture;
    auto operator<=>(const PattKey&) const = default;
};

class Compctx;
PattKey patt_key(const Patt& pattern, const Compctx& ctx);
std::uint64_t compent_shape(CompentRef id, const Compctx& ctx);
std::uint64_t scope_shape(bool comptime);
std::uint64_t region_shape();
std::uint64_t literal_shape();
std::uint64_t expr_shape();
std::uint64_t slice_shape();
std::uint64_t pointer_shape();
std::uint64_t nominal_shape();
std::uint64_t sum_shape();
std::uint64_t aggregate_shape(Kind kind);
} // namespace islang
