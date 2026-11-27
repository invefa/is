#pragma once
#include "diagnostics/diagnostic.hpp"
#include <optional>
#include <variant>
#include <vector>

namespace islang::syntax {
enum class Ref : std::size_t {};

struct Name {
    std::string text;
    SourceSpan  span;
};

struct Path {
    std::vector<Name> names;
};

struct Number {
    std::string spelling;
};

struct Retain {
    Ref  operand;
    bool resolve;
};

struct Tuple {
    std::vector<Ref> parts;
};

struct Subscript {
    Ref              base;
    std::vector<Ref> indices;
};

struct Parameter {
    std::optional<Name> name;
    Ref                 type;
};

struct Function {
    std::vector<Parameter> parameters;
    Ref                    result;
    std::optional<Ref>     body;
};

struct Call {
    Ref              callee;
    std::vector<Ref> arguments;
};

struct Nominal {
    Ref type;
};

struct Solve {
    Ref operand;
};

struct Group {
    std::optional<Ref> inner;
};

struct Conditional {
    Ref                condition, consequent;
    std::optional<Ref> alternative;
};

struct Binary {
    std::string op;
    SourceSpan  location;
    Ref         lhs, rhs;
};

struct Let {
    bool               mut;
    std::optional<Ref> type;
    std::optional<Ref> initial;
};

struct Declaration {
    std::optional<Name> label;
    Ref                 target;
    bool                exported{};
};

struct Import {
    Ref space;
};

struct Assignment {
    Ref lhs, rhs;
};

struct ExpressionStatement {
    Ref value;
};

using Statement = std::variant<Declaration, Assignment, ExpressionStatement, Import>;

struct Block {
    std::vector<Statement> statements;
    std::optional<Ref>     tail;
};

struct ConstBlock {
    Block body;
};

struct Space {
    Block body;
};

struct Struct {
    Block body;
};

using Form = std::variant<Path, Number, Group, Binary, Conditional, Let, Block, Struct, Space,
                          Tuple, Subscript, Nominal, Function, Call, Solve, Retain, ConstBlock>;

struct Node {
    SourceSpan span;
    Form       form;
};

struct Tree {
    Block             root;
    std::vector<Node> nodes;

    const Node& operator[](Ref ref) const {
        return nodes[static_cast<std::size_t>(ref)];
    }
};
} // namespace islang::syntax
