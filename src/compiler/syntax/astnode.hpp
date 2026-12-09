#pragma once
#include "highlight.hpp"
#include "report/diag.hpp"
#include "base/control.hpp"
#include "base/value.hpp"
#include <deque>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
enum class Kind;
enum class TokenKind;
}

namespace islang::parser {
enum class ParsentRef : std::size_t {};

struct Name {
    std::string text;
    Span        span;
    bool        builtin{};
};

struct KindKeyword {
    Kind kind;
};

struct Path {
    ParsentRef        base;
    std::vector<Name> names;
};

struct SpaceSelection {
    struct Item {
        std::optional<Name> name;
        std::optional<Name> alias;
        Span                span;
    };

    ParsentRef       base;
    std::vector<Item> items;
};

struct Dot {
    ParsentRef lhs, rhs;
};

struct Literal {
    std::variant<std::string, bool> value;
    std::optional<ValueType>        suffix{};
    bool                            real{};
};

struct StringLiteral {
    std::string spelling;
};

struct CharacterLiteral {
    std::string spelling;
};

struct Mod {
    std::vector<Name> path;
    std::optional<std::string> string_path;
    std::optional<Span>        string_span;
};

struct Retain {
    ParsentRef operand;
    bool       resolve;
};

struct TuplePart {
    std::optional<Name> name;
    ParsentRef          operand;
};

struct Tuple {
    std::vector<TuplePart> parts;
    bool pack{};
};

struct Slice {
    ParsentRef                base;
    std::optional<ParsentRef> lower, upper;
    bool                      range;
};

struct Pointer {
    ParsentRef operand;
    bool writable{};
};

struct MutableTarget {
    ParsentRef operand;
};

struct Indirect {
    ParsentRef operand;
    bool       address;
    bool       writable{};
};

struct Subscript {
    ParsentRef base, index;
};

struct ArrayInit {
    struct Entry {
        ParsentRef value;
        std::optional<ParsentRef> key;
        bool colon{};
    };
    std::vector<Entry> elements;
};

enum class ParameterTail { none, repeat, rest };

struct Parameter {
    std::optional<Name> name;
    ParsentRef          type;
    ParameterTail       tail{};
    bool                external{};
    std::optional<ParsentRef> initial{};
};

struct Fn {
    std::vector<Parameter>    parameters;
    std::optional<ParsentRef> result;
    std::optional<ParsentRef> body;
    std::optional<ParsentRef> operator_pattern{};
};

struct FnFromProto {
    ParsentRef prototype, body;
};

struct Stub {
    std::optional<Name> implementation;
};

struct Call {
    ParsentRef              callee;
    std::vector<ParsentRef> arguments;
    std::optional<ParsentRef> inserted{};
};

struct FormApplication {
    ParsentRef              callee;
    std::vector<ParsentRef> arguments;
    bool                    explicit_expansion{};
    std::optional<ParsentRef> inserted{};
};

struct Lexeme {
    TokenKind kind;
    std::string spelling;
    Span span;
    std::size_t line;
};

struct ExternalApplication {
    ParsentRef callee;
    std::vector<Lexeme> input;
};

struct LexicalToken { Lexeme token; };

struct LexicalInput {
    std::vector<Lexeme> tokens;
};

struct LexicalPattern {
    struct Style {
        Highlight kind;
        Span span;
    };
    struct Item {
        std::optional<Lexeme> token;
        std::optional<ParsentRef> pattern;
        std::optional<Style> highlight{};
    };
    std::vector<Item> items;
};

struct RedirectScope {
    ParsentRef operand;
};

struct Type {
    ParsentRef type;
};

struct BarList {
    std::vector<ParsentRef> operands;
};

struct Unary {
    ParsentRef  operand;
    std::string op;
};

struct Update {
    ParsentRef operand;
    bool       increment, prefix;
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

enum class PattSyntax {
    any, exact, constraint, capture, either, tuple, pack, array, structure, variant, scope, constscope,
    region, literal, bindings, array_type, slice_type, pointer_type, expr, expr_operation, name_binding,
    signature, nominal, sum, concept_structure, pattern, construction, category, pattern_structure, span, place, typed_value
};

struct PattTerm {
    PattSyntax kind;
    std::vector<ParsentRef> parts{};
    std::optional<ParsentRef> operand{};
    std::optional<Name> name{};
    std::vector<std::size_t> gaps{};
    bool unordered{};
    bool writable{};
    bool optional_access{};
    bool optional_initial{};
    bool legacy_capture{};
    // Named selectors correspond to entries in parts.
    std::vector<Name> fields{};
    std::optional<Kind> binding_kind{};
    std::vector<std::optional<ParsentRef>> binding_constraints{};
    struct TupleSelector {
        std::optional<Name> name;
        std::optional<ParsentRef> pattern;
    };
    std::vector<TupleSelector> tuple_selectors{};
    std::string operation{};
    std::optional<Kind> signature_kind{};
    std::vector<bool> relations{};
    std::vector<std::size_t> repeats{};
    std::vector<ParsentRef> initialization_targets{};
    bool capture_exported{true};
    std::optional<Name> rest_capture;
};

struct PattExpression {
    ParsentRef term;
};

struct PattApplication {
    ParsentRef pattern, subject;
};

struct Concept {
    struct Requirement {
        ParsentRef subject, constraint;
        Span relation;
        bool exact;
    };

    struct Setup {
        std::size_t before;
        ParsentRef scope;
        bool subject{};
    };
    std::vector<Requirement> requirements;
    std::vector<Setup> setup;
    bool subject{};
};

struct MatchArm {
    ParsentRef pattern, value;
};

struct Match {
    ParsentRef           subject;
    std::vector<MatchArm> arms;
    std::optional<ParsentRef> label;
};

struct Conditional {
    ParsentRef                condition, consequent;
    std::optional<ParsentRef> alternative;
    bool                      group_condition{};
};

struct LoopLimit {
    std::size_t count;
    Span span;
};

struct While {
    std::optional<ParsentRef> condition;
    ParsentRef                body;
    std::optional<ParsentRef> alternative;
    bool                      block_arms{};
    std::optional<ParsentRef>  label{};
    std::optional<LoopLimit> comptime_limit{};
};

struct Exit {
    ExitKind                  kind;
    std::optional<ParsentRef> value;
    std::optional<ParsentRef> label{};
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

struct BindingConstraint {
    std::optional<ParsentRef> term;
};

struct Declaration {
    std::optional<Name> label;
    ParsentRef          target;
    bool                exported{};
    bool                is_static{};
    std::optional<Span> binding_operator{};
    std::optional<BindingConstraint> constraint{};
    bool expand_members{};
    std::optional<ParsentRef> computed_name{};
    std::optional<Span> unowned_region_warning{};
    bool injected{};
    bool overload{};
    bool named_callable{};
    std::optional<ParsentRef> operator_pattern{};
};

struct Import {
    ParsentRef space;
    bool       exported{};
    std::optional<Name> fallback_name{};
    bool injected{};
};

struct Assignment {
    ParsentRef lhs, rhs;
    Span       location;
    std::string compound;
    bool        field_initializer{};
};

struct DoStmt {
    ParsentRef value;
    bool expand_fields{};
    bool injected{};
    std::optional<Span> deferred{};
};

struct Export {
    Name       abi;
    ParsentRef target, symbol;
    Span       span;
    bool       shorthand{};
};

using Statement = std::variant<Declaration, Assignment, DoStmt, Import, Export>;

enum class MemberSyntax { ordinary, union_fields, enum_variants };

struct Scope {
    std::vector<Statement>    statements;
    std::optional<ParsentRef> tail;
    bool                     introduces_done{true};
    std::optional<std::size_t> in_bindings;
    std::optional<ParsentRef>  label{};
    bool                      comptime_bindings{};
    bool                      demand_regions{};
    bool                      form_exports{};
    MemberSyntax              member_syntax{};
};

struct ConstScope {
    Scope body;
};

struct FormParameter {
    Name       name;
    ParsentRef constraint;
    ParameterTail tail{};
    bool external{};
    bool inferred{};
    std::optional<ParsentRef> initial{};
};

struct Form {
    std::vector<FormParameter>    parameters;
    std::optional<ParsentRef>      result;
    std::variant<ParsentRef, Scope> body;
    bool                          expanding{};
};

struct Space {
    Scope body;
};

struct Struct {
    Scope body;
};

struct BracedInit {
    ParsentRef              type;
    std::vector<ParsentRef> arguments;
    std::optional<Scope>    body;
    std::optional<ParsentRef> fn_tail{};
};

struct Union {
    Scope body;
};

struct Enum {
    Scope body;
};

using AstNodeAs =
    std::variant<Name, KindKeyword, Path, SpaceSelection, Dot, Literal, StringLiteral, CharacterLiteral, Group, Binary, Conditional, Match, While, Exit,
                 Let, Assignment, Scope, Struct, BracedInit, Union, Enum, Space, Tuple, Subscript, Slice, Pointer, MutableTarget, Indirect, ArrayInit, Type, BarList, Fn,
                 FnFromProto, Stub, Call, FormApplication, Unary, Update, LogicalNot, ConstExpr, Solve,
                 Retain, ConstScope, Form, Mod, PattTerm, PattExpression, PattApplication, Concept,
                 ExternalApplication, LexicalToken, LexicalInput, LexicalPattern, RedirectScope>;

struct AstNode {
    Span      span;
    AstNodeAs as;
    std::vector<Span> operators{};
    std::optional<std::size_t> body_start{};
};

struct Parsent {
    Scope                root;
    std::deque<AstNode> nodes;

    const AstNode& operator[](ParsentRef ref) const {
        return nodes[static_cast<std::size_t>(ref)];
    }

    bool is_never_type(const Solve& syntax) const {
        const auto* unit = std::get_if<Group>(&(*this)[syntax.operand].as);
        return unit && !unit->inner;
    }
};
} // namespace islang::parser
