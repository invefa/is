#include "syntax.hpp"
#include "json.hpp"
#include "product.hpp"
#include "compiler/semantic/kind.hpp"
#include "compiler/semantic/occurrence.hpp"
#include <algorithm>
#include <span>
#include <type_traits>

namespace islang::analysis {
namespace {
using namespace parser;

struct Node {
    Span                      span;
    std::string_view          kind;
    std::string               label;
    std::optional<Span>       selection;
    std::vector<ParsentRef>   children;
    std::optional<Product>   product{};
    std::vector<Span>        operators{};
    bool                     builtin{};
    std::optional<Highlight> highlight{};

    void child(std::optional<ParsentRef> ref) {
        if (ref)
            children.push_back(*ref);
    }

    void append(const std::vector<ParsentRef>& refs) {
        children.insert(children.end(), refs.begin(), refs.end());
    }
};

class SyntaxTree {
    const Parsent&    parsent;
    std::vector<Node> nodes;
    const SemanticTrace& trace;

    ParsentRef add(Node node) {
        auto id = ParsentRef{nodes.size()};
        nodes.push_back(std::move(node));
        return id;
    }

    void named_child(Node& parent, std::string_view kind, const Name& name,
                     std::optional<ParsentRef> target = {}, std::optional<Span> op = {},
                     std::optional<ParsentRef> constraint = {}) {
        Node node{name.span, kind, name.text, name.span};
        if (target) {
            auto span = parsent[*target].span;
            node.span = {std::min(span.begin, name.span.begin), std::max(span.end, name.span.end)};
            node.child(target);
        }
        if (constraint)
            constraint_child(node, *constraint);
        if (op)
            node.operators.push_back(*op);
        parent.child(add(std::move(node)));
    }

    void constraint_child(Node& parent, ParsentRef ref) {
        if (std::holds_alternative<KindKeyword>(parsent[ref].as)) {
            parent.child(ref);
            return;
        }
        if (auto kind = kind_reference(parsent, ref)) {
            const auto& node = parsent[ref];
            const auto* path = std::get_if<Path>(&node.as);
            auto span = path ? path->names.back().span : node.span;
            Node constraint{node.span, "kind", std::string(kind_spelling(*kind)), span};
            if (path) {
                const auto& base = parsent[path->base];
                constraint.child(add({base.span, "prelude", "Kinds", base.span}));
            }
            parent.child(add(std::move(constraint)));
            return;
        }
        parent.child(ref);
    }

    void computed_binding(Node& parent, const Declaration& declaration) {
        const auto name = *declaration.computed_name;
        const auto target = declaration.target;
        Node node{{parsent[name].span.begin, parsent[target].span.end}, "computed binding", {}, {}, {name}};
        if (declaration.constraint && declaration.constraint->term)
            constraint_child(node, *declaration.constraint->term);
        node.child(target);
        if (declaration.binding_operator)
            node.operators.push_back(*declaration.binding_operator);
        parent.child(add(std::move(node)));
    }

    void write_node(std::ostream& out, const Node& node, std::span<const std::size_t> indices) const {
        out << "{\"kind\":";
        write_string(out, node.kind);
        out << ",\"range\":";
        write_span(out, node.span);
        if (!node.label.empty()) {
            out << ",\"label\":";
            write_string(out, node.label);
        }
        if (node.selection) {
            out << ",\"selection\":";
            write_span(out, *node.selection);
        }
        if (node.builtin)
            out << ",\"builtin\":true";
        if (node.highlight) {
            out << ",\"highlight\":";
            write_string(out, highlight_spelling(*node.highlight));
        }
        if (node.product) {
            out << ",\"product\":";
            write_product(out, *node.product);
        }
        if (!node.operators.empty()) {
            out << ",\"operators\":";
            write_array(out, node.operators, [&](Span span) { write_span(out, span); });
        }
        out << ",\"children\":";
        write_array(out, node.children, [&](ParsentRef ref) { out << indices[static_cast<std::size_t>(ref)]; });
        out << '}';
    }

    void scope(Node& parent, const Scope& scope) {
        parent.child(scope.label);
        for (const auto& statement : scope.statements) {
            std::visit([&](const auto& statement) {
                using T = std::decay_t<decltype(statement)>;
                if constexpr (std::is_same_v<T, Declaration>) {
                    if (statement.operator_pattern) {
                        Node node{{parsent[*statement.operator_pattern].span.begin,
                                   parsent[statement.target].span.end}, "operator overload", {}, {},
                                  {*statement.operator_pattern, statement.target}};
                        if (statement.binding_operator)
                            node.operators.push_back(*statement.binding_operator);
                        parent.child(add(std::move(node)));
                    } else if (statement.label) {
                        auto kind = std::holds_alternative<Mod>(parsent[statement.target].as)
                            ? "module" : statement.exported ? "export" : "binding";
                        named_child(parent, kind, *statement.label, statement.target,
                                    statement.binding_operator,
                                    statement.constraint ? statement.constraint->term : std::nullopt);
                    } else if (statement.computed_name)
                        computed_binding(parent, statement);
                    else
                        parent.child(statement.target);
                } else if constexpr (std::is_same_v<T, Import>) {
                    auto ref = add({parsent[statement.space].span, "import", {}, {},
                                    {statement.space}});
                    parent.child(ref);
                } else if constexpr (std::is_same_v<T, Assignment>) {
                    auto span = Span{parsent[statement.lhs].span.begin,
                                     parsent[statement.rhs].span.end};
                    Node node{span, "assignment", statement.compound.empty() ? "=" : statement.compound + "=", {}, {statement.lhs, statement.rhs}};
                    node.operators.push_back(statement.location);
                    parent.child(add(std::move(node)));
                } else if constexpr (std::is_same_v<T, Export>) {
                    parent.child(add({statement.span, "control", "export", {},
                                      {statement.target, statement.symbol}}));
                } else {
                    if (statement.deferred) {
                        Node node{{statement.deferred->begin, parsent[statement.value].span.end},
                                  "defer", {}, {}, {statement.value}};
                        node.operators.push_back(*statement.deferred);
                        parent.child(add(std::move(node)));
                    } else {
                        parent.child(statement.value);
                    }
                }
            }, statement);
        }
        parent.child(scope.tail);
    }

    void braces(Node& node, std::size_t open) {
        node.operators.push_back({open, open + 1});
        node.operators.push_back({node.span.end - 1, node.span.end});
    }

    Node describe(ParsentRef ref) {
        const auto& syntax = parsent[ref];
        Node node{syntax.span, {}};
        node.operators = syntax.operators;
        std::visit([&]<class T>(const T& item) {
            if constexpr (std::is_same_v<T, Name>) {
                node.kind = "name";
                node.label = item.text;
                node.builtin = item.builtin;
            } else if constexpr (std::is_same_v<T, KindKeyword>) {
                node.kind = "kind";
                node.label = kind_spelling(item.kind);
                node.selection = syntax.span;
            } else if constexpr (std::is_same_v<T, Mod>) {
                node.kind = "mod";
                if (item.string_path)
                    node.label = *item.string_path;
                for (const auto& segment : item.path)
                    named_child(node, "name", segment);
            } else if constexpr (std::is_same_v<T, SpaceSelection>) {
                node.kind = "spaceSelection";
                node.child(item.base);
                for (const auto& member : item.items) {
                    if (member.name)
                        named_child(node, "name", *member.name);
                    if (member.alias)
                        named_child(node, "binding", *member.alias);
                }
            } else if constexpr (std::is_same_v<T, Path>) {
                node.kind = "path";
                node.child(item.base);
                for (const auto& name : item.names)
                    named_child(node, "name", name);
            } else if constexpr (std::is_same_v<T, Binary> || std::is_same_v<T, Dot>) {
                node.kind = std::is_same_v<T, Binary> ? "binary" : "dot";
                if constexpr (std::is_same_v<T, Binary>)
                    node.label = item.op;
                node.children = {item.lhs, item.rhs};
            } else if constexpr (std::is_same_v<T, BarList>) {
                const bool values = trace.bitwise_lists.contains(ref);
                const bool keys = trace.array_key_lists.contains(ref);
                node.kind = keys ? "array keys" : values ? "bitwise list" : "sum";
                node.label = keys ? "Array initializer keys" : values ? "Bitwise or" : "Sum type";
                node.children = item.operands;
            } else if constexpr (std::is_same_v<T, Literal>) {
                node.kind = "literal";
            } else if constexpr (std::is_same_v<T, StringLiteral>) {
                node.kind = "string";
            } else if constexpr (std::is_same_v<T, CharacterLiteral>) {
                node.kind = "literal";
                node.label = "Character literal";
            } else if constexpr (std::is_same_v<T, Group>) {
                node.kind = item.inner ? "group" : "unit";
                node.child(item.inner);
            } else if constexpr (std::is_same_v<T, Assignment>) {
                node.kind = "assignment";
                node.label = "=";
                node.children = {item.lhs, item.rhs};
            } else if constexpr (std::is_same_v<T, FnFromProto>) {
                node.kind = "fn";
                node.children = {item.prototype, item.body};
            } else if constexpr (std::is_same_v<T, Match>) {
                node.kind = "match";
                node.child(item.label);
                node.child(item.subject);
                for (const auto& arm : item.arms) {
                    node.child(arm.pattern);
                    node.child(arm.value);
                }
            } else if constexpr (std::is_same_v<T, PattExpression>) {
                node.kind = "pattern";
                node.child(item.term);
            } else if constexpr (std::is_same_v<T, PattApplication>) {
                node.kind = "pattern application";
                node.children = {item.pattern, item.subject};
            } else if constexpr (std::is_same_v<T, PattTerm>) {
                node.kind = "pattern";
                static constexpr std::string_view patterns[] = {
                    "Wildcard", "Exact match", "Constraint", "Capture", "Alternative",
                    "Tuple pattern", "Pack pattern", "Array pattern", "Struct pattern", "Variant or sum pattern",
                    "Scope pattern", "Constscope pattern", "Region pattern", "Literal pattern",
                    "Binding pattern", "Array type pattern", "Slice type pattern", "Pointer type pattern",
                    "Expression pattern", "Expression operation pattern", "Name binding pattern",
                    "Signature pattern", "Nominal type pattern", "Sum type pattern", "Concept pattern",
                    "Pattern category", "Constructor pattern", "Keyword category", "Pattern structure",
                    "Span pattern", "Place pattern", "Typed value pattern",
                };
                node.label = patterns[static_cast<std::size_t>(item.kind)];
                if (trace.sum_patterns.contains(ref))
                    node.label = "Sum type pattern";
                if (item.binding_kind)
                    node.label = std::string(kind_spelling(*item.binding_kind)) + " binding pattern";
                if (item.signature_kind)
                    node.label = std::string(kind_spelling(*item.signature_kind)) + " signature pattern";
                if (item.kind == PattSyntax::place && item.writable)
                    node.label = "Writable place pattern";
                if (!item.operation.empty() && item.kind != PattSyntax::pattern_structure)
                    node.label = "Expression pattern " + item.operation;
                if (item.kind == PattSyntax::construction) {
                    node.child(item.operand);
                    for (std::size_t i = 0; i < item.initialization_targets.size(); ++i) {
                        node.child(item.initialization_targets[i]);
                        node.child(item.parts[i]);
                    }
                } else {
                    if (item.fields.empty() && item.tuple_selectors.empty() && !item.name)
                        node.children = item.parts;
                    node.child(item.operand);
                }
                if (item.rest_capture && item.rest_capture->text != "_")
                    named_child(node, "pattern rest capture", *item.rest_capture, {});
                if (item.name && item.name->text != "_")
                    named_child(node, "pattern capture", *item.name, item.parts.front());
                else if (item.name)
                    node.child(item.parts.front());
                for (std::size_t i = 0; i < item.tuple_selectors.size(); ++i) {
                    const auto& selector = item.tuple_selectors[i];
                    if (selector.name) {
                        named_child(node, "pattern tuple selector", *selector.name, item.parts[i]);
                    } else {
                        if (selector.pattern) {
                            const auto* group = std::get_if<Group>(&parsent[*selector.pattern].as);
                            const auto* term = group && group->inner
                                ? std::get_if<PattTerm>(&parsent[*group->inner].as) : nullptr;
                            if (term && term->name && !item.signature_kind)
                                named_child(node, "pattern index capture", *term->name, term->parts.front());
                            else
                                node.child(selector.pattern);
                        }
                        if (!item.signature_kind || i >= item.fields.size())
                            node.child(item.parts[i]);
                    }
                }
                for (std::size_t i = 0; i < item.fields.size(); ++i) {
                    if (item.fields[i].text.empty())
                        node.child(item.parts[i]);
                    else if (item.binding_kind)
                        named_child(node, "pattern member", item.fields[i], item.parts[i],
                                    {}, item.binding_constraints[i]);
                    else if (item.signature_kind)
                        named_child(node, "pattern parameter", item.fields[i], item.parts[i]);
                    else
                        named_child(node, "pattern field", item.fields[i], item.parts[i]);
                }
                if (item.signature_kind && !item.fields.empty() && item.parts.size() > item.fields.size())
                    node.child(item.parts.back());
            } else if constexpr (std::is_same_v<T, Concept>) {
                node.kind = "concept";
                for (const auto& setup : item.setup)
                    node.child(setup.scope);
                for (const auto& requirement : item.requirements) {
                    node.child(add({{parsent[requirement.subject].span.begin,
                                     parsent[requirement.constraint].span.end},
                                    "concept requirement", requirement.exact ? "<=>" : "=>", {},
                                    {requirement.subject, requirement.constraint}}));
                }
            } else if constexpr (std::is_same_v<T, Conditional>) {
                node.kind = "if";
                node.children = {item.condition, item.consequent};
                node.child(item.alternative);
            } else if constexpr (std::is_same_v<T, While>) {
                node.kind = item.condition ? "while" : "loop";
                node.child(item.condition);
                node.child(item.body);
                node.child(item.alternative);
                node.child(item.label);
            } else if constexpr (std::is_same_v<T, Exit>) {
                switch (item.kind) {
                    case ExitKind::return_:   node.kind = "return"; break;
                    case ExitKind::done:      node.kind = "done"; break;
                    case ExitKind::break_:    node.kind = "break"; break;
                    case ExitKind::continue_: node.kind = "continue"; break;
                }
                node.child(item.value);
                node.child(item.label);
            } else if constexpr (std::is_same_v<T, Let>) {
                node.kind = "region";
                if (item.mut)
                    node.label = "mut";
                node.child(item.type);
                node.child(item.initial);
            } else if constexpr (std::is_same_v<T, Scope>) {
                node.kind = item.in_bindings ? "scoped binding" : "scope";
                if (syntax.body_start)
                    braces(node, *syntax.body_start);
                scope(node, item);
            } else if constexpr (std::is_same_v<T, Struct>) {
                node.kind = "struct";
                scope(node, item.body);
            } else if constexpr (std::is_same_v<T, Union>) {
                node.kind = "union";
                scope(node, item.body);
            } else if constexpr (std::is_same_v<T, Space>) {
                node.kind = "space";
                scope(node, item.body);
            } else if constexpr (std::is_same_v<T, ConstScope>) {
                node.kind = "constscope";
                if (syntax.body_start)
                    braces(node, *syntax.body_start);
                scope(node, item.body);
            } else if constexpr (std::is_same_v<T, Enum>) {
                node.kind = "enum";
                for (const auto& entry : item.body.statements) {
                    const auto* variant = std::get_if<Declaration>(&entry);
                    if (!variant)
                        continue;
                    if (variant->label)
                        named_child(node, "variant", *variant->label, variant->target, variant->binding_operator,
                                    variant->constraint ? variant->constraint->term : std::nullopt);
                    else if (variant->computed_name)
                        computed_binding(node, *variant);
                }
            } else if constexpr (std::is_same_v<T, Tuple>) {
                node.kind = item.pack ? "pack" : "tuple";
                for (const auto& part : item.parts) {
                    if (part.name)
                        named_child(node, "component", *part.name, part.operand);
                    else
                        node.child(part.operand);
                }
            } else if constexpr (std::is_same_v<T, Slice>) {
                node.kind = item.range ? "slice" : "slice type";
                node.child(item.base);
                node.child(item.lower);
                node.child(item.upper);
            } else if constexpr (std::is_same_v<T, MutableTarget>) {
                node.kind = "mutable target";
                node.child(item.operand);
            } else if constexpr (std::is_same_v<T, Pointer> || std::is_same_v<T, Indirect>) {
                if constexpr (std::is_same_v<T, Pointer>)
                    node.kind = "pointer type";
                else
                    node.kind = !item.address ? "dereference" :
                        item.writable ? "mutable address" : "address";
                node.child(item.operand);
            } else if constexpr (std::is_same_v<T, Subscript>) {
                node.kind = "subscript";
                node.child(item.base);
                node.child(item.index);
            } else if constexpr (std::is_same_v<T, ArrayInit>) {
                node.kind = "array initializer";
                for (const auto& entry : item.elements) {
                    node.child(entry.key);
                    node.child(entry.value);
                }
            } else if constexpr (std::is_same_v<T, BracedInit>) {
                node.kind = "initializer";
                node.child(item.type);
                node.append(item.arguments);
                if (item.body)
                    scope(node, *item.body);
            } else if constexpr (std::is_same_v<T, Stub>) {
                node.kind = "stub";
                if (item.implementation)
                    node.operators.push_back(item.implementation->span);
            } else if constexpr (std::is_same_v<T, Type>) {
                node.kind = "type";
                node.child(item.type);
            } else if constexpr (std::is_same_v<T, Fn>) {
                node.kind = item.body ? "fn" : "fn signature";
                node.child(item.operator_pattern);
                for (const auto& parameter : item.parameters) {
                    if (parameter.name)
                        named_child(node, "parameter", *parameter.name, parameter.type);
                    else
                        node.child(parameter.type);
                    node.child(parameter.initial);
                }
                if (item.result)
                    node.child(*item.result);
                node.child(item.body);
            } else if constexpr (std::is_same_v<T, parser::Form>) {
                node.kind = "form";
                node.product = form_product(parsent, item);
                for (const auto& parameter : item.parameters) {
                    Node param{parameter.name.span, "parameter", parameter.name.text,
                               parameter.name.span};
                    auto constraint = parameter.constraint;
                    constraint_child(param, constraint);
                    param.span.end = std::max(parameter.name.span.end, parsent[constraint].span.end);
                    if (parameter.initial) {
                        param.span.end = std::max(param.span.end, parsent[*parameter.initial].span.end);
                        param.child(*parameter.initial);
                    }
                    node.child(add(std::move(param)));
                }
                if (item.result)
                    constraint_child(node, *item.result);
                if (auto ref = std::get_if<ParsentRef>(&item.body))
                    node.child(*ref);
                else {
                    const auto start = *syntax.body_start;
                    const auto& contents = std::get<Scope>(item.body);
                    Node body{{contents.label ? parsent[*contents.label].span.begin : start,
                               syntax.span.end}, "form body"};
                    braces(body, start);
                    scope(body, contents);
                    node.child(add(std::move(body)));
                }
            } else if constexpr (std::is_same_v<T, ExternalApplication>) {
                node.kind = "external application";
                auto normalized = trace.external_calls.find({syntax.span.begin, syntax.span.end});
                if (normalized == trace.external_calls.end() || !normalized->second)
                    node.child(item.callee);
                else {
                    node.child(normalized->second->callee);
                    node.append(normalized->second->arguments);
                }
            } else if constexpr (std::is_same_v<T, LexicalToken>) {
                node.kind = "lexical token";
                node.label = item.token.spelling;
            } else if constexpr (std::is_same_v<T, LexicalInput>) {
                node.kind = "lexical input";
                // The outer braces and their marker remain on the input. Each escaped
                // token gets its own source range and operators for inspection.
                if (node.operators.size() > 3) {
                    for (std::size_t i = 2; i + 1 < node.operators.size() - 1; i += 2) {
                        const auto marker = node.operators[i];
                        const auto quoted = node.operators[i + 1];
                        node.child(add({{marker.begin, quoted.end}, "lexical token", {}, {}, {},
                                        {}, {marker, quoted}}));
                    }
                    node.operators.erase(node.operators.begin() + 2, node.operators.end() - 1);
                }
                if (auto fragments = trace.lexical_fragments.find({syntax.span.begin, syntax.span.end});
                    fragments != trace.lexical_fragments.end())
                    node.append(fragments->second);
            } else if constexpr (std::is_same_v<T, LexicalPattern>) {
                node.kind = "pattern";
                node.label = "Lexical pattern";
                auto marker = node.operators.begin() + 2;
                for (const auto& part : item.items) {
                    node.child(part.pattern);
                    if (part.token) {
                        const auto quote = *marker++;
                        const auto quoted = part.token->span;
                        Node token{{quote.begin, quoted.end}, "lexical token", part.token->spelling,
                                   {}, {}, {}, {quote, quoted}};
                        if (part.highlight) {
                            const auto style = *part.highlight;
                            Node selector{style.span, "highlight category", {}, {}, {}, {}, {style.span}};
                            selector.highlight = style.kind;
                            token.highlight = style.kind;
                            node.child(add(std::move(selector)));
                        }
                        node.child(add(std::move(token)));
                    }
                }
                node.operators.resize(2);
            } else if constexpr (std::is_same_v<T, RedirectScope>) {
                node.kind = "redirect scope";
                node.child(item.operand);
            } else if constexpr (std::is_same_v<T, Call> || std::is_same_v<T, FormApplication>) {
                node.kind = std::is_same_v<T, Call> ? "call" : "form application";
                node.child(item.inserted);
                node.child(item.callee);
                node.append(item.arguments);
            } else {
                if constexpr (std::is_same_v<T, Unary>) {
                    node.kind = "unary";
                    node.label = item.op;
                } else if constexpr (std::is_same_v<T, Update>) {
                    node.kind = "update";
                    node.label = item.increment ? "++" : "--";
                } else if constexpr (std::is_same_v<T, LogicalNot>)
                    node.kind = "logical not";
                else if constexpr (std::is_same_v<T, ConstExpr>)
                    node.kind = "const";
                else if constexpr (std::is_same_v<T, Solve>) {
                    if (trace.expansions.contains(ref))
                        node.kind = "boundary expansion";
                    else
                        node.kind = parsent.is_never_type(item) ? "never type" : "solve";
                } else {
                    static_assert(std::is_same_v<T, Retain>);
                    node.kind = item.resolve ? "retain target" : "retain";
                }
                node.child(item.operand);
            }
        }, syntax.as);
        return node;
    }

public:
    SyntaxTree(const Parsent& input, const SemanticTrace& semantics)
        : parsent(input), nodes(input.nodes.size()), trace(semantics) {}

    void write(std::ostream& out, std::size_t source_size) {
        const auto syntax_nodes = nodes.size();
        for (std::size_t i = 0; i < syntax_nodes; ++i) {
            if (parsent[ParsentRef{i}].span.end <= source_size) {
                auto node = describe(ParsentRef{i});
                nodes[i] = std::move(node);
            }
        }
        Node root{{0, source_size}, "file"};
        scope(root, parsent.root);
        auto root_index = static_cast<std::size_t>(add(std::move(root)));
        std::vector<std::size_t> indices(nodes.size());
        std::vector<const Node*> visible;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (!nodes[i].kind.empty()) {
                indices[i] = visible.size();
                visible.push_back(&nodes[i]);
            }
        }
        out << "{\"root\":" << indices[root_index] << ",\"nodes\":";
        write_array(out, visible, [&](const Node* node) { write_node(out, *node, indices); });
        out << '}';
    }
};
} // namespace

void write_syntax(std::ostream& out, const parser::Parsent& parsent, std::size_t source_size,
                  const SemanticTrace& trace) {
    SyntaxTree(parsent, trace).write(out, source_size);
}
} // namespace islang::analysis
