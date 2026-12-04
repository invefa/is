#pragma once

#include "compiler/semantic/occurrence.hpp"
#include "compiler/syntax/astnode.hpp"
#include "compiler/syntax/sugar.hpp"
#include <map>
#include <set>

namespace islang {
class Compctx;
class Sources;

namespace parser {
// Render the parsed entity construction with the binding and call sugar expanded.
// Elaborated references also allow explicit field and tuple selectors.
class Isprim {
    const Parsent& parsent;
    const Compctx* ctx;
    const SemanticTrace* trace;
    Sugars sugars;
    mutable Sugars emitted_sugars;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> resolved;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> bindings;
    std::set<ParsentRef> deferred_comptime_scopes;
    std::map<ParsentRef, Scope> expression_bodies;
    std::vector<Span> form_ranges;

    struct DoneFrame {
        const Scope* scope;
        bool inserted;
    };
    mutable std::vector<DoneFrame> done_frames;
    mutable std::map<const Scope*, std::string> exit_labels;
    std::map<const Scope*, std::pair<std::size_t, std::size_t>> scope_positions;
    mutable std::set<std::string> occupied_names;
    mutable std::size_t next_label{};
    mutable std::size_t next_spread{};
    mutable bool const_arms{};

    std::optional<CompentRef> resolved_compent(ParsentRef ref) const;
    std::string type_spelling(CompentRef type, unsigned depth = 0) const;
    std::string_view type_path(Span range) const;
    std::string region_type(ParsentRef ref) const;
    std::string fn_result(ParsentRef ref) const;
    std::string form_result(ParsentRef ref) const;
    std::string_view number_suffix(ParsentRef ref) const;
    const Path* implicit_owner(ParsentRef ref) const;
    bool retain(Sugar sugar) const;
    std::string inferred_constraint(const Declaration& declaration) const;
    std::string constraint_spelling(ParsentRef ref) const;
    std::string statement(const Statement& statement) const;
    std::string binding(const Declaration& declaration) const;
    enum class Tail { normal, compent, grouped, construction };
    std::string block(const Scope& scope, bool arm = false, Tail tail = Tail::normal,
                      std::string_view leading_statements = {}) const;
    std::string scoped_regions(const Scope& scope, Span range) const;
    bool contains_exit(Span range) const;
    std::string temporary_name() const;
    std::string label_operand(parser::ParsentRef label) const;
    std::string exit_label() const;
    std::string next_exit_label() const;
    std::string render_file() const;
    std::string binary(const Binary& binary, int minimum) const;
    const SemanticTrace::DotSelection* dot_selection(ParsentRef ref) const;
    std::string dot(ParsentRef ref, const Dot& syntax) const;
    std::string enum_call(const Call& syntax, const EnumCall& selection, Span span) const;
    std::optional<std::string> positional_initializers(
        CompentRef type, std::string_view owner, const std::vector<ParsentRef>& arguments) const;
    std::string subscript(ParsentRef ref) const;
    std::vector<TuplePart> expanded_parts(const std::vector<TuplePart>& parts, bool pack) const;
    std::string list(const std::vector<TuplePart>& parts, bool pack,
                     std::optional<ParsentRef> callee = {}) const;
    std::string application(ParsentRef callee, const std::vector<ParsentRef>& arguments, bool pack) const;
    std::string expression_list(const std::vector<ParsentRef>& refs, std::string_view separator) const;
    std::string operand(ParsentRef ref) const;

public:
    explicit Isprim(const Parsent& parsent, const Compctx* ctx = nullptr,
                    const SemanticTrace* trace = nullptr, Sugars sugars = {});
    std::string expression(ParsentRef ref, std::string_view receiver = {}) const;
    std::string file(bool module) const;
    std::vector<Diag> check_sugars(const Sources& sources) const;
};
} // namespace parser
} // namespace islang
