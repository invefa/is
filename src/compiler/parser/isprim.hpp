#pragma once

#include "compiler/semantic/occurrence.hpp"
#include "compiler/parser/astnode.hpp"
#include <map>
#include <set>

namespace islang {
class Compctx;

namespace parser {
// Render the parsed entity construction with the binding and call sugar expanded.
// Elaborated references also allow explicit field and tuple selectors.
class Isprim {
    const Parsent& parsent;
    const Compctx* ctx;
    const SemanticTrace* trace;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> resolved;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> bindings;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> member_references;

    struct DoneFrame {
        const Scope* scope;
        bool inserted;
    };
    mutable std::vector<DoneFrame> done_frames;
    mutable std::map<const Scope*, std::string> exit_labels;
    std::map<const Scope*, std::pair<std::size_t, std::size_t>> scope_positions;
    mutable std::set<std::string> occupied_names;
    mutable std::size_t next_label{};
    mutable bool const_arms{};

    std::optional<CompentRef> entity(ParsentRef ref) const;
    std::string type_spelling(CompentRef type, unsigned depth = 0) const;
    std::string_view type_path(Span range) const;
    std::string inferred_constraint(const Declaration& declaration) const;
    std::string constraint_spelling(ParsentRef ref) const;
    std::string statement(const Statement& statement) const;
    std::string binding(const Declaration& declaration) const;
    std::string block(const Scope& scope, bool arm = false) const;
    std::string exit_label() const;
    std::string next_exit_label() const;
    std::string render_file() const;
    std::string binary(const Binary& binary, int minimum) const;
    std::string dot(const Dot& dot) const;
    std::string subscript(ParsentRef ref) const;
    std::string expression_list(const std::vector<ParsentRef>& refs, std::string_view separator) const;
    std::string operand(ParsentRef ref) const;

public:
    explicit Isprim(const Parsent& parsent, const Compctx* ctx = nullptr,
                    const SemanticTrace* trace = nullptr);
    std::string expression(ParsentRef ref, std::string_view receiver = {}) const;
    std::string file(bool module) const;
};
} // namespace parser
} // namespace islang
