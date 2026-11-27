#pragma once
#include "report/diag.hpp"
#include <optional>
#include <variant>
#include <vector>

namespace islang::parser {
enum class ParsentRef : std::size_t {};

struct Name {
    std::string text;
    Span        span;
};

struct Index {
    std::string digits;
    Span        span;
};

using MemberSelector = std::variant<Name, Index>;

struct Member {
    ParsentRef                  base;
    std::vector<MemberSelector> selectors;
};

struct Literal {
    std::variant<std::string, bool> value;
};

struct Retain {
    ParsentRef operand;
    bool       resolve;
};

struct Tuple {
    std::vector<ParsentRef> parts;
};

struct Subscript {
    ParsentRef              base;
    std::vector<ParsentRef> indices;
};

struct Parameter {
    std::optional<Name> name;
    ParsentRef          type;
};

struct Fn {
    std::vector<Parameter>    parameters;
    ParsentRef                result;
    std::optional<ParsentRef> body;
};

struct FnCall {
    ParsentRef              callee;
    std::vector<ParsentRef> arguments;
};

struct Type {
    ParsentRef type;
};

struct LogicalNot {
    ParsentRef operand;
};

struct ConstExpr {
    ParsentRef operand;
};

struct Solve {
    ParsentRef operand;
};

struct Group {
    std::optional<ParsentRef> inner;
};

struct Conditional {
    ParsentRef                condition, consequent;
    std::optional<ParsentRef> alternative;
};

struct Binary {
    std::string op;
    Span        location;
    ParsentRef  lhs, rhs;
};

struct Let {
    bool                      mut;
    std::optional<ParsentRef> type;
    std::optional<ParsentRef> initial;
};

struct Declaration {
    std::optional<Name> label;
    ParsentRef          target;
    bool                exported{};
};

struct Import {
    ParsentRef space;
};

struct Assignment {
    ParsentRef lhs, rhs;
};

struct DoStmt {
    ParsentRef value;
};

using Statement = std::variant<Declaration, Assignment, DoStmt, Import>;

struct Scope {
    std::vector<Statement>    statements;
    std::optional<ParsentRef> tail;
};

struct ConstScope {
    Scope body;
};

struct Space {
    Scope body;
};

struct Struct {
    Scope body;
};

struct Union {
    Scope body;
};

struct EnumVariant {
    Name                      name;
    std::optional<ParsentRef> payload;
};

struct Enum {
    std::vector<EnumVariant> variants;
};

using AstNodeAs = std::variant<Name, Member, Literal, Group, Binary, Conditional, Let, Scope,
                               Struct, Union, Enum, Space, Tuple, Subscript, Type, Fn, FnCall,
                               LogicalNot, ConstExpr, Solve, Retain, ConstScope>;

struct AstNode {
    Span      span;
    AstNodeAs as;
};

struct Parsent {
    Scope                root;
    std::vector<AstNode> nodes;

    const AstNode& operator[](ParsentRef ref) const {
        return nodes[static_cast<std::size_t>(ref)];
    }
};
} // namespace islang::parser
