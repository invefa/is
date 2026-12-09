#pragma once
#include "expr.hpp"
#include "form.hpp"
#include "kind.hpp"
#include "patt.hpp"
#include "base/value.hpp"
#include "semnode.hpp"
#include "lexical_scope.hpp"
#include "compiler/syntax/astnode.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct BaseType {
    ValueType type;
};

struct Literal {
    Scalar value;
};

struct Unit {};

enum class RegionAccess { immutable, writable, inherited };

struct Region {
    CompentRef            type;
    RegionAccess          access;
    std::optional<EntRef> initial;
    bool                  is_static{};
};

struct FieldPlace {
    CompentRef base;
    CompentRef field;
};

struct Name {
    std::string               spelling;
    std::optional<CompentRef> target;
    std::optional<Span> origin{};
};

struct ConstScope {
    std::shared_ptr<const parser::Parsent> source;
    parser::ParsentRef                     definition;
    Bindings                               captures;
    std::optional<CompentRef>              result;
    bool                                   active{};
    std::shared_ptr<const Bindings>         form_caller{};
};

struct ConceptRequirement {
    std::shared_ptr<const Bindings> scope;
    std::optional<EntRef> left;
    std::optional<EntRef> right;
};

struct Concept {
    std::optional<parser::ParsentRef> definition;
    Bindings captures;
    bool subject{};
    std::vector<CompentRef> conjunction{};
    std::optional<bool> satisfied{};
    std::vector<ConceptRequirement> requirements{};
    std::size_t prepared_setups{};
    std::shared_ptr<const Bindings> deferred_setup_scope{};
    std::shared_ptr<const Bindings> form_caller{};
};

using SpaceSetup = std::shared_ptr<const std::vector<SemNode>>;
using SpaceStep = std::variant<EntRef, SpaceSetup>;

struct Space {
    Bindings exports;
    std::map<std::string, Span, std::less<>> private_members{};
    std::vector<SpaceStep> initialization{};
    std::optional<Span> pattern_site{};
    Bindings operators{};
};

struct Tuple {
    std::vector<CompentRef> parts;
    Bindings                members;
    bool                    operator==(const Tuple&) const = default;
};

struct Pack {
    std::vector<CompentRef> parts;
    Bindings members;
    bool operator==(const Pack&) const = default;
};

struct Array {
    CompentRef    element;
    std::int64_t  extent;
    std::optional<CompentRef> index_enum{};
    bool                      operator==(const Array&) const = default;
};

struct Slice {
    CompentRef element;
    bool operator==(const Slice&) const = default;
};

struct Pointer {
    CompentRef target;
    bool writable{};
    bool operator==(const Pointer&) const = default;
};

struct Dereference {
    CompentRef type;
    EntRef     pointer;
};

struct ArrayInit {
    CompentRef          type;
    std::vector<EntRef> elements;
    std::optional<SemTree> program{};
    std::optional<std::vector<EntRef>> inputs{};
};

struct TupleInit {
    CompentRef          type;
    std::vector<EntRef> parts;
};

struct ArrayIndex {
    CompentRef type;
    EntRef     base, index;
    bool bounds_proven{};
};

struct FnType {
    std::vector<CompentRef> parameters;
    CompentRef              result;
    parser::ParameterTail   tail{};
    std::optional<std::size_t> repeated{};
    bool                    operator==(const FnType&) const = default;
};

struct FnProto {
    CompentRef               signature;
    std::vector<std::string> names;
    std::vector<std::optional<Span>> declarations{};
    std::optional<CompentRef> result_proto{};
    std::vector<std::size_t> external{};
    std::vector<std::optional<CompentRef>> defaults{};
};

enum class BuiltinFn { assert_ };
using ScalarIntrinsic = std::variant<BinaryOp, Relation>;

struct Fn {
    CompentRef               signature;
    std::vector<CompentRef>  parameters;
    std::optional<EntRef>    body;
    std::optional<BuiltinFn> builtin;
    std::optional<ExitId>    return_target;
    std::vector<std::string> names{};
    std::vector<std::size_t> external{};
    std::vector<std::optional<CompentRef>> defaults{};
    std::optional<ScalarIntrinsic> intrinsic{};
    bool stub{};
};

struct Nominal {
    CompentRef underlying;
};

struct Struct {
    std::vector<CompentRef> fields;
    std::vector<CompentRef> static_regions;
    Bindings                members;
};

struct StructInit {
    CompentRef          type;
    std::vector<EntRef> arguments;
};

struct FieldInitialization {
    CompentRef  field;
    EntRef      source;
    std::size_t position;
};

struct ExplicitInitializers {
    std::vector<FieldInitialization> writes;
    // Includes opaque steps between writes, but excludes setup and defaults.
    std::size_t extent{};
};

struct InstanceInit {
    CompentRef type;
    EntRef     instance;
    SemTree    program;
    ExplicitInitializers explicit_initializers;
};

struct Union {
    std::vector<CompentRef> regions;
    Bindings                members;
};

struct UnionInit {
    CompentRef           type;
    std::optional<EntRef> initial;
};

struct UnionMember {
    EntRef     base;
    CompentRef member;
};

struct EnumVariant {
    CompentRef  owner;
    std::size_t index;
    CompentRef  payload;
    std::optional<CompentRef> region{};
};

struct EnumInit {
    CompentRef           variant;
    std::optional<EntRef> payload;
};

struct Enum {
    Bindings variants;
    Bindings members;
};

struct SumType {
    std::vector<CompentRef> variants;
};

struct CapturedScope {
    parser::ParsentRef definition;
    Bindings captures;
    std::shared_ptr<const Bindings> form_caller{};
};

struct Scope {
    SemTree body;
    std::optional<CapturedScope> captured{};
};

struct ParameterReference {
    std::size_t index;
    std::string name;
};

using TypeAs = std::variant<BaseType, Unit, Struct, Tuple, Array, Slice, Pointer, Enum, Union, SumType, FnType, Nominal>;

struct Type {
    TypeAs as;
    bool stub{};
};

// Each type has one entity reference, shared by aliases and equal structural constructions.
struct LexicalToken {
    parser::Lexeme token;
};

struct LexicalTokens {
    std::shared_ptr<const std::vector<parser::Lexeme>> tokens;
    Span source;
};

struct Symbol {
    std::vector<EntRef> candidates;
    std::map<CompentRef, std::vector<CompentRef>> operator_parameters{};
};

using Compent = std::variant<Type, Literal, Region, FieldPlace, Expr, StructInit, InstanceInit,
                             UnionInit, UnionMember, EnumVariant, EnumInit, Scope, Name, ConstScope, Space,
                             Dereference, ArrayInit, TupleInit, ArrayIndex,
                             FnProto, Fn, Form, Patt, Concept, Pack, ParameterReference, LexicalToken, LexicalTokens, Symbol>;

template <class Facet>
const Facet* type_if(const Compent* compent) {
    const auto* type = std::get_if<Type>(compent);
    return type ? std::get_if<Facet>(&type->as) : nullptr;
}

template <class Facet>
bool has_type(const Compent& compent) {
    return type_if<Facet>(&compent) != nullptr;
}

template <class Facet>
const Facet& type_as(const Compent& compent) {
    return std::get<Facet>(std::get<Type>(compent).as);
}

template <class Facet>
Facet& type_as(Compent& compent) {
    return std::get<Facet>(std::get<Type>(compent).as);
}
} // namespace islang
