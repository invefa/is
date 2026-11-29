#pragma once

#include "compiler/semantic/occurrence.hpp"
#include "compiler/parser/astnode.hpp"
#include <map>

namespace islang {
class Compctx;

namespace parser {
// Render the parsed entity construction with the binding and call sugar expanded.
// Elaborated references also allow explicit field and tuple selectors.
class Isprim {
    const Parsent& parsent;
    const Compctx* ctx;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> resolved;
    std::map<std::pair<std::size_t, std::size_t>, CompentRef> member_references;

    std::optional<CompentRef> entity(ParsentRef ref) const;
    std::string statement(const Statement& statement) const;
    std::string binding(const Declaration& declaration) const;
    std::string block(const Scope& scope) const;
    std::string scoped_binding(const Scope& scope) const;
    std::string binary(const Binary& binary, int minimum) const;
    std::string dot(const Dot& dot) const;
    std::string subscript(ParsentRef ref) const;
    std::string expression_list(const std::vector<ParsentRef>& refs, std::string_view separator) const;
    std::string operand(ParsentRef ref) const;

public:
    explicit Isprim(const Parsent& parsent, const Compctx* ctx = nullptr,
                    const SemanticTrace* trace = nullptr);
    std::string expression(ParsentRef ref) const;
    std::string file(bool module) const;
};
} // namespace parser
} // namespace islang
