#pragma once
#include "diagnostics/diagnostic.hpp"
#include <optional>
#include <variant>
#include <vector>

namespace islang::syntax {
enum class Ref : std::size_t {};
struct Name { std::string text; SourceSpan span; };
struct Path { std::vector<Name> names; };
struct Number { std::string spelling; };
struct Group { std::optional<Ref> inner; };
struct Binary { char op; SourceSpan location; Ref lhs, rhs; };
struct Let { bool mut; std::optional<Ref> type; std::optional<Ref> initial; };
struct Declaration { std::optional<Name> label; Ref target; };
struct Assignment { Ref lhs, rhs; };
struct ExpressionStatement { Ref value; };
using Statement = std::variant<Declaration, Assignment, ExpressionStatement>;
struct Block { std::vector<Statement> statements; std::optional<Ref> tail; };
struct Struct { Block body; };
using Form = std::variant<Path, Number, Group, Binary, Let, Block, Struct>;
struct Node { SourceSpan span; Form form; };
struct Tree {
    Block root;
    std::vector<Node> nodes;
    const Node& operator[](Ref ref) const { return nodes[static_cast<std::size_t>(ref)]; }
};
}
