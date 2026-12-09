#include "parse_cache.hpp"
#include <algorithm>

namespace islang {
namespace {
using namespace parser;

constexpr std::size_t cache_budget = 8 * 1024 * 1024;
constexpr std::size_t cache_entries = 32;
// Approximate the nested storage of names, tokens, and child lists from source size.
constexpr std::size_t nested_bytes_per_source_byte = 64;

struct Relocate {
    std::size_t origin, first_node;

    void operator()(Span& x) const { x.begin += origin; x.end += origin; }
    void operator()(ParsentRef& x) const { x = ParsentRef{static_cast<std::size_t>(x) + first_node}; }
    template<class T> void operator()(std::optional<T>& x) const { if (x) (*this)(*x); }
    template<class T> void operator()(std::vector<T>& x) const { for (auto& item : x) (*this)(item); }
    template<class... T> void operator()(std::variant<T...>& x) const { std::visit(*this, x); }
    template<class T, class U, class... V> void operator()(T& x, U& y, V&... z) const {
        (*this)(x); (*this)(y); ((*this)(z), ...);
    }

    void operator()(AstNode& x) const {
        (*this)(x.span, x.as, x.operators);
        if (x.body_start) *x.body_start += origin;
    }
    void operator()(Name& x) const { (*this)(x.span); }
    void operator()(Path& x) const { (*this)(x.base, x.names); }
    void operator()(SpaceSelection::Item& x) const { (*this)(x.name, x.alias, x.span); }
    void operator()(SpaceSelection& x) const { (*this)(x.base, x.items); }
    void operator()(Dot& x) const { (*this)(x.lhs, x.rhs); }
    void operator()(KindKeyword&) const {}
    void operator()(Literal&) const {}
    void operator()(StringLiteral&) const {}
    void operator()(CharacterLiteral&) const {}
    void operator()(Mod& x) const { (*this)(x.path, x.string_span); }
    void operator()(Retain& x) const { (*this)(x.operand); }
    void operator()(TuplePart& x) const { (*this)(x.name, x.operand); }
    void operator()(Tuple& x) const { (*this)(x.parts); }
    void operator()(Slice& x) const { (*this)(x.base, x.lower, x.upper); }
    void operator()(Pointer& x) const { (*this)(x.operand); }
    void operator()(MutableTarget& x) const { (*this)(x.operand); }
    void operator()(Indirect& x) const { (*this)(x.operand); }
    void operator()(Subscript& x) const { (*this)(x.base, x.index); }
    void operator()(ArrayInit::Entry& x) const { (*this)(x.value, x.key); }
    void operator()(ArrayInit& x) const { (*this)(x.elements); }
    void operator()(Parameter& x) const { (*this)(x.name, x.type, x.initial); }
    void operator()(Fn& x) const { (*this)(x.parameters, x.result, x.body, x.operator_pattern); }
    void operator()(Stub& x) const { (*this)(x.implementation); }
    void operator()(FnFromProto& x) const { (*this)(x.prototype, x.body); }
    void operator()(Call& x) const { (*this)(x.callee, x.arguments, x.inserted); }
    void operator()(FormApplication& x) const { (*this)(x.callee, x.arguments, x.inserted); }
    void operator()(Lexeme& x) const { (*this)(x.span); }
    void operator()(ExternalApplication& x) const { (*this)(x.callee, x.input); }
    void operator()(LexicalToken& x) const { (*this)(x.token); }
    void operator()(LexicalInput& x) const { (*this)(x.tokens); }
    void operator()(LexicalPattern::Style& x) const { (*this)(x.span); }
    void operator()(LexicalPattern::Item& x) const { (*this)(x.token, x.pattern, x.highlight); }
    void operator()(LexicalPattern& x) const { (*this)(x.items); }
    void operator()(RedirectScope& x) const { (*this)(x.operand); }
    void operator()(Type& x) const { (*this)(x.type); }
    void operator()(BarList& x) const { (*this)(x.operands); }
    void operator()(Unary& x) const { (*this)(x.operand); }
    void operator()(Update& x) const { (*this)(x.operand); }
    void operator()(LogicalNot& x) const { (*this)(x.operand); }
    void operator()(ConstExpr& x) const { (*this)(x.operand); }
    void operator()(Solve& x) const { (*this)(x.operand); }
    void operator()(Group& x) const { (*this)(x.inner); }
    void operator()(PattTerm::TupleSelector& x) const { (*this)(x.name, x.pattern); }
    void operator()(PattTerm& x) const {
        (*this)(x.parts, x.operand, x.name, x.fields, x.binding_constraints,
                x.tuple_selectors, x.initialization_targets, x.rest_capture);
    }
    void operator()(PattExpression& x) const { (*this)(x.term); }
    void operator()(PattApplication& x) const { (*this)(x.pattern, x.subject); }
    void operator()(Concept::Requirement& x) const { (*this)(x.subject, x.constraint, x.relation); }
    void operator()(Concept::Setup& x) const { (*this)(x.scope); }
    void operator()(Concept& x) const { (*this)(x.requirements, x.setup); }
    void operator()(MatchArm& x) const { (*this)(x.pattern, x.value); }
    void operator()(Match& x) const { (*this)(x.subject, x.arms, x.label); }
    void operator()(Conditional& x) const { (*this)(x.condition, x.consequent, x.alternative); }
    void operator()(While& x) const {
        (*this)(x.condition, x.body, x.alternative, x.label);
        if (x.comptime_limit)
            (*this)(x.comptime_limit->span);
    }
    void operator()(Exit& x) const { (*this)(x.value, x.label); }
    void operator()(Binary& x) const { (*this)(x.location, x.lhs, x.rhs); }
    void operator()(Let& x) const { (*this)(x.type, x.initial); }
    void operator()(BindingConstraint& x) const { (*this)(x.term); }
    void operator()(Declaration& x) const {
        (*this)(x.label, x.target, x.binding_operator, x.constraint, x.computed_name, x.unowned_region_warning,
                x.operator_pattern);
    }
    void operator()(Import& x) const { (*this)(x.space, x.fallback_name); }
    void operator()(Assignment& x) const { (*this)(x.lhs, x.rhs, x.location); }
    void operator()(DoStmt& x) const { (*this)(x.value, x.deferred); }
    void operator()(Export& x) const { (*this)(x.abi, x.target, x.symbol, x.span); }
    void operator()(Scope& x) const { (*this)(x.statements, x.tail, x.label); }
    void operator()(ConstScope& x) const { (*this)(x.body); }
    void operator()(FormParameter& x) const { (*this)(x.name, x.constraint, x.initial); }
    void operator()(Form& x) const { (*this)(x.parameters, x.result, x.body); }
    void operator()(Space& x) const { (*this)(x.body); }
    void operator()(Struct& x) const { (*this)(x.body); }
    void operator()(BracedInit& x) const { (*this)(x.type, x.arguments, x.body, x.fn_tail); }
    void operator()(Union& x) const { (*this)(x.body); }
    void operator()(Enum& x) const { (*this)(x.body); }
    void operator()(DiagNote& x) const { (*this)(x.span); }
    void operator()(Diag& x) const { (*this)(x.span, x.notes); }
};
} // namespace

ParseCache::Entry::Entry(std::string_view source, bool recover, bool strict)
    : text(source), recovery(recover), restricted(strict) {
    controls.restricted = restricted;
    auto result = parse_into(text, 0, syntax, recovery ? &diagnostics : nullptr, &controls);
    if (result)
        syntax.root = std::move(*result);
    else
        error = std::move(result.error());
}

std::size_t ParseCache::Entry::bytes() const {
    return sizeof(Entry) + text.size() * nested_bytes_per_source_byte + syntax.nodes.size() * sizeof(AstNode);
}

Result<parser::Scope> ParseCache::parse(std::string_view text, std::size_t origin, Parsent& parsent,
                                       std::vector<Diag>* diagnostics, FileControls& controls) {
    if (text.size() >= cache_budget / nested_bytes_per_source_byte)
        return parse_into(text, origin, parsent, diagnostics, &controls);
    const auto found = std::ranges::find_if(entries, [&](const Entry& entry) {
        return entry.recovery == (diagnostics != nullptr) && entry.restricted == controls.restricted && entry.text == text;
    });
    if (found == entries.end()) {
        entries.emplace_front(text, diagnostics != nullptr, controls.restricted);
        occupied += entries.front().bytes();
    } else {
        entries.splice(entries.begin(), entries, found);
    }
    const auto& cached = entries.front();
    const Relocate relocate{origin, parsent.nodes.size()};
    controls = cached.controls;
    auto root = cached.syntax.root;
    auto error = cached.error;
    if (diagnostics) {
        for (auto diagnostic : cached.diagnostics) {
            relocate(diagnostic);
            diagnostics->push_back(std::move(diagnostic));
        }
    }
    for (auto node : cached.syntax.nodes) {
        relocate(node);
        parsent.nodes.push_back(std::move(node));
    }
    while (occupied > cache_budget || entries.size() > cache_entries) {
        occupied -= entries.back().bytes();
        entries.pop_back();
    }
    relocate(root, error);
    if (error)
        return std::move(*error);
    return root;
}
} // namespace islang
