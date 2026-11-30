#include "isprim.hpp"
#include "operators.hpp"
#include "compiler/compctx.hpp"
#include <algorithm>

namespace islang::parser {
namespace {
auto key(Span span) {
    return std::pair{span.begin, span.end};
}

template <typename Range, typename Render>
std::string join(const Range& items, std::string_view separator, Render render) {
    std::string output;
    bool first = true;
    for (const auto& item : items) {
        if (!first)
            output += separator;
        first = false;
        output += render(item);
    }
    return output;
}

std::string indent(std::string_view text) {
    std::string output = "    ";
    for (std::size_t i = 0; i < text.size(); ++i) {
        output += text[i];
        if (text[i] == '\n' && i + 1 != text.size())
            output += "    ";
    }
    return output;
}
} // namespace

Isprim::Isprim(const Parsent& parsent, const Compctx* ctx, const SemanticTrace* trace)
    : parsent(parsent), ctx(ctx), trace(trace) {
    scope_positions.emplace(&parsent.root, std::pair<std::size_t, std::size_t>{0, 0});
    for (const auto& node : parsent.nodes) {
        if (auto name = std::get_if<Name>(&node.as))
            occupied_names.insert(name->text);
        const Scope* scope = std::get_if<Scope>(&node.as);
        if (auto constant = std::get_if<ConstScope>(&node.as))
            scope = &constant->body;
        else if (auto form = std::get_if<Form>(&node.as))
            scope = std::get_if<Scope>(&form->body);
        if (scope)
            scope_positions.emplace(scope, key(node.span));
    }
    if (!trace)
        return;
    for (const auto& item : trace->occurrences) {
        if (item.instantiated)
            continue;
        if (item.role == OccurrenceRole::binding)
            bindings.try_emplace(key(item.range), item.entity);
        if (item.role == OccurrenceRole::binding || item.role == OccurrenceRole::parameter)
            continue;
        resolved.try_emplace(key(item.range), item.entity);
        if (item.role == OccurrenceRole::reference && item.declaration)
            member_references.try_emplace(key(item.range), item.entity);
    }
}

std::optional<CompentRef> Isprim::entity(ParsentRef ref) const {
    auto result = resolved.find(key(parsent[ref].span));
    return result == resolved.end() ? std::nullopt : std::optional{result->second};
}

std::string Isprim::type_spelling(CompentRef type, unsigned depth) const {
    if (!ctx || depth >= 12)
        return {};
    if (type == Compctx::unit)
        return "()";
    if (type == Compctx::bool_type)
        return "::bool";
    if (type == Compctx::str_type)
        return "::str";
    const auto& entity = (*ctx)[type];
    if (auto base = std::get_if<Basetype>(&entity); base && is_number(base->type))
        return "::" + std::string(number_name(base->type));
    auto decorate = [&](CompentRef element, std::string suffix) {
        auto value = type_spelling(element, depth + 1);
        return value.empty() ? value : "(" + value + ")" + suffix;
    };
    if (auto pointer = std::get_if<islang::Pointer>(&entity))
        return decorate(pointer->target, "*");
    if (auto slice = std::get_if<islang::Slice>(&entity))
        return decorate(slice->element, "[]");
    if (auto array = std::get_if<Array>(&entity))
        return decorate(array->element, "[" + std::to_string(array->extent) + "i64]");
    if (auto fn = std::get_if<FnType>(&entity)) {
        std::string parameters;
        for (auto item : fn->parameters) {
            auto spelling = type_spelling(item, depth + 1);
            if (spelling.empty())
                return {};
            if (!parameters.empty())
                parameters += ", ";
            parameters += spelling;
        }
        auto result = type_spelling(fn->result, depth + 1);
        if (std::holds_alternative<FnType>((*ctx)[fn->result]) && !result.empty())
            result = "(" + result + ")";
        return result.empty() ? result : "fn(" + parameters + "): " + result;
    }
    return {};
}

std::string Isprim::inferred_constraint(const Declaration& declaration) const {
    auto binding = bindings.find(key(declaration.label->span));
    if (ctx && binding != bindings.end()) {
        if (auto kind = entity_kind(binding->second, *ctx))
            return "::Kinds::" + std::string(kind_member(*kind));
    }
    return "_";
}

std::string Isprim::constraint_spelling(ParsentRef ref) const {
    if (auto value = entity(ref); ctx && value)
        if (const auto* kind = std::get_if<Kind>(&(*ctx)[*value]))
            return "::Kinds::" + std::string(kind_member(*kind));
    return expression(ref);
}

std::string Isprim::binding(const Declaration& declaration) const {
    std::string output = declaration.label->text;
    if (declaration.constraint) {
        const auto& constraint = *declaration.constraint;
        auto term = constraint.term ? constraint_spelling(*constraint.term) : inferred_constraint(declaration);
        output += term.starts_with("::") ? ": " + term : ":" + term;
    }
    return output + " = " + expression(declaration.target);
}

std::string Isprim::statement(const Statement& statement) const {
    if (auto declaration = std::get_if<Declaration>(&statement)) {
        if (!declaration->label)
            return expression(declaration->target) + ";";
        if (declaration->is_static) {
            const auto& let = std::get<Let>(parsent[declaration->target].as);
            std::string output = let.mut ? "static mut " : "static ";
            output += declaration->label->text;
            output += ":";
            output += let.type ? expression(*let.type) : "_";
            if (let.initial)
                output += " = " + expression(*let.initial);
            return output + ";";
        }
        return std::string(declaration->exported ? "pub use " : "use ") + binding(*declaration) + ";";
    }
    if (auto import = std::get_if<Import>(&statement))
        return std::string(import->exported ? "pub use " : "use ") + expression(import->space) + ";";
    if (auto assign = std::get_if<Assignment>(&statement))
        return expression(assign->lhs) + " " + assign->compound + "= " + expression(assign->rhs) + ";";
    return expression(std::get<DoStmt>(statement).value) + ";";
}

std::string Isprim::next_exit_label() const {
    std::string candidate;
    do {
        candidate = "__exit" + std::to_string(next_label++);
    } while (occupied_names.contains(candidate));
    return "@" + candidate;
}

std::string Isprim::exit_label() const {
    bool crosses_inserted_block = false;
    for (auto frame = done_frames.rbegin(); frame != done_frames.rend(); ++frame) {
        if (frame->inserted) {
            crosses_inserted_block = true;
            continue;
        }
        if (!crosses_inserted_block)
            return {};
        if (frame->scope->label)
            return expression(*frame->scope->label);
        auto [label, fresh] = exit_labels.try_emplace(frame->scope);
        if (fresh)
            label->second = next_exit_label();
        return label->second;
    }
    return {};
}

std::string Isprim::block(const Scope& scope, bool arm) const {
    const auto inserted = scope.in_bindings.has_value();
    const auto owns_done = scope.introduces_done && !(arm && const_arms);
    if (inserted || owns_done)
        done_frames.push_back({&scope, inserted});
    std::string output = "{";
    if (!scope.statements.empty() || scope.tail) {
        output += "\n";
        for (const auto& item : scope.statements)
            output += indent(statement(item)) + "\n";
        if (scope.tail)
            output += indent(expression(*scope.tail)) + "\n";
    }
    output += "}";
    if (inserted || owns_done)
        done_frames.pop_back();
    if (scope.label)
        return expression(*scope.label) + " " + output;
    if (auto label = exit_labels.find(&scope); label != exit_labels.end())
        return label->second + " " + output;
    return output;
}

std::string Isprim::expression_list(const std::vector<ParsentRef>& refs, std::string_view separator) const {
    return join(refs, separator, [&](auto ref) { return expression(ref); });
}

std::string Isprim::operand(ParsentRef ref) const {
    const auto& node = parsent[ref].as;
    auto result = expression(ref);
    if (std::holds_alternative<Fn>(node) || std::holds_alternative<Form>(node) ||
        std::holds_alternative<FnFromProto>(node) ||
        std::holds_alternative<ConstExpr>(node) || std::holds_alternative<Conditional>(node) ||
        std::holds_alternative<While>(node) || std::holds_alternative<Unary>(node) ||
        std::holds_alternative<LogicalNot>(node) || std::holds_alternative<Indirect>(node) ||
        std::holds_alternative<Retain>(node) || std::holds_alternative<Type>(node) ||
        std::holds_alternative<Binary>(node))
        return "(" + result + ")";
    return result;
}

std::string Isprim::binary(const Binary& syntax, int minimum) const {
    const auto level = binary_precedence(syntax.op);
    auto at = [&](ParsentRef ref, int parent) {
        auto inner = std::get_if<Binary>(&parsent[ref].as);
        return inner ? binary(*inner, parent) : expression(ref);
    };
    auto output = at(syntax.lhs, level) + " " + syntax.op + " " + at(syntax.rhs, level + 1);
    return level < minimum ? "(" + output + ")" : output;
}

std::string_view Isprim::type_path(Span range) const {
    if (trace)
        if (auto path = trace->type_paths.find(key(range)); path != trace->type_paths.end())
            return path->second;
    return {};
}

std::string Isprim::dot(const Dot& syntax) const {
    auto left = operand(syntax.lhs);
    const auto& right = parsent[syntax.rhs];
    auto owner = type_path(right.span);
    if (auto name = std::get_if<Name>(&right.as)) {
        auto member = member_references.find(key(right.span));
        if (ctx && member != member_references.end()) {
            const auto& compent = (*ctx)[member->second];
            if (auto position = std::get_if<ArrayIndex>(&compent)) {
                if (auto index = ctx->integer_value(position->index.id))
                    return left + "." + std::to_string(*index);
            }
            if (auto lhs = entity(syntax.lhs)) {
                if (auto tuple = std::get_if<islang::Tuple>(&(*ctx)[*lhs])) {
                    auto position = lookup(tuple->members, name->text);
                    if (auto index = position ? ctx->integer_value(*position) : std::nullopt)
                        return left + "." + std::to_string(*index);
                }
            }
            return left + "." + (owner.empty() ? "_" : std::string(owner)) + "::" + name->text;
        }
        return left + "." + name->text;
    }
    if (!owner.empty()) {
        auto ref = syntax.rhs;
        while (const auto* group = std::get_if<Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        if (const auto* path = std::get_if<Path>(&parsent[ref].as))
            if (const auto* name = std::get_if<Name>(&parsent[path->base].as); name && name->text == "_")
                return left + "." + std::string(owner) + "::" +
                    join(path->names, "::", [](const Name& item) { return item.text; });
    }
    return left + "." + expression(syntax.rhs);
}

std::string Isprim::subscript(ParsentRef ref) const {
    std::vector<ParsentRef> indices;
    const auto resolved_type = entity(ref);
    while (auto step = std::get_if<Subscript>(&parsent[ref].as)) {
        indices.push_back(step->index);
        ref = step->base;
    }
    auto output = operand(ref);
    const auto suffix = [&](auto index) { return "[" + expression(index) + "]"; };
    if (indices.size() > 1 && ctx && resolved_type && ctx->is_type(*resolved_type)) {
        for (std::size_t i = 0; i < indices.size(); ++i) {
            output += suffix(indices[i]);
            if (i + 1 < indices.size())
                output = "(" + output + ")";
        }
    } else {
        for (auto it = indices.rbegin(); it != indices.rend(); ++it)
            output += suffix(*it);
    }
    return output;
}

std::string Isprim::expression(ParsentRef ref, std::string_view receiver) const {
    return std::visit([&]<class T>(const T& item) -> std::string {
        if constexpr (std::is_same_v<T, Name>) {
            if (auto kind = kind_reference(parsent, ref))
                return "::Kinds::" + std::string(kind_member(*kind));
            return item.builtin ? "::" + item.text : item.text;
        } else if constexpr (std::is_same_v<T, Literal>) {
            if (auto boolean = std::get_if<bool>(&item.value))
                return *boolean ? "true" : "false";
            auto output = std::get<std::string>(item.value);
            if (item.suffix)
                output += number_name(*item.suffix);
            else if (auto value = entity(ref); ctx && value && is_number(ctx->value_type(*value)))
                output += number_name(ctx->value_type(*value));
            return output;
        } else if constexpr (std::is_same_v<T, StringLiteral>) {
            return item.spelling;
        } else if constexpr (std::is_same_v<T, Mod>) {
            if (item.string_path)
                return "mod \"" + *item.string_path + "\"";
            return "mod " + join(item.path, "::", [](const Name& name) { return name.text; });
        } else if constexpr (std::is_same_v<T, Let>) {
            std::string result = item.mut ? "let mut:" : "let:";
            auto type = item.type ? expression(*item.type) : std::string{};
            if (type.empty()) {
                if (auto value = entity(ref); ctx && value)
                    if (auto region = ctx->region_of(*value))
                        type = type_spelling(region->type);
                if (type.empty())
                    type = type_path(parsent[ref].span);
            }
            if (type.starts_with("::"))
                result += " ";
            result += type.empty() ? "_" : type;
            if (item.initial)
                result += " = " + expression(*item.initial, type);
            return result;
        } else if constexpr (std::is_same_v<T, Path>) {
            return operand(item.base) + "::" +
                join(item.names, "::", [](const Name& name) { return name.text; });
        } else if constexpr (std::is_same_v<T, SpaceSelection>) {
            auto members = join(item.items, ", ", [](const auto& member) -> std::string {
                if (member.alias)
                    return member.name->text + " as " + member.alias->text;
                return member.name ? member.name->text : "*";
            });
            return operand(item.base) + "::{" + members + "}";
        } else if constexpr (std::is_same_v<T, Group>) {
            return item.inner ? "(" + expression(*item.inner, receiver) + ")" : "()";
        } else if constexpr (std::is_same_v<T, Binary>) {
            return binary(item, 1);
        } else if constexpr (std::is_same_v<T, Assignment>) {
            return expression(item.lhs) + " = " + expression(item.rhs);
        } else if constexpr (std::is_same_v<T, Dot>) {
            return dot(item);
        } else if constexpr (std::is_same_v<T, ArrayInit>) {
            return "[" + expression_list(item.elements, ", ") + "]";
        } else if constexpr (std::is_same_v<T, Subscript>) {
            return subscript(ref);
        } else if constexpr (std::is_same_v<T, Slice>) {
            auto output = operand(item.base) + "[";
            if (item.lower)
                output += expression(*item.lower);
            else if (item.range)
                output += "0usize";
            if (item.range)
                output += "..";
            if (item.upper)
                output += expression(*item.upper);
            return output + "]";
        } else if constexpr (std::is_same_v<T, Tuple>) {
            auto contents = join(item.parts, ", ", [&](const auto& part) {
                return (part.name ? part.name->text + ":" : std::string{}) + expression(part.operand);
            });
            return "(" + contents + (item.parts.size() == 1 && !item.parts[0].name ? ",)" : ")");
        } else if constexpr (std::is_same_v<T, Type>) {
            return "type " + operand(item.type);
        } else if constexpr (std::is_same_v<T, Pointer>) {
            return operand(item.operand) + "*";
        } else if constexpr (std::is_same_v<T, Indirect>) {
            return std::string(item.address ? "&(" : "*(") + expression(item.operand) + ")";
        } else if constexpr (std::is_same_v<T, Unary>) {
            return item.op + "(" + expression(item.operand) + ")";
        } else if constexpr (std::is_same_v<T, LogicalNot>) {
            return "!(" + expression(item.operand) + ")";
        } else if constexpr (std::is_same_v<T, Update>) {
            auto op = std::string(item.increment ? "++" : "--");
            auto target = "(" + expression(item.operand) + ")";
            return item.prefix ? op + target : target + op;
        } else if constexpr (std::is_same_v<T, Retain>) {
            const auto prefix = item.resolve ? "@:" : "@";
            const auto& value = parsent[item.operand].as;
            if (std::holds_alternative<Name>(value) || std::holds_alternative<Path>(value))
                return prefix + expression(item.operand);
            return prefix + ("(" + expression(item.operand) + ")");
        } else if constexpr (std::is_same_v<T, Solve>) {
            return operand(item.operand) + "!";
        } else if constexpr (std::is_same_v<T, ConstExpr>) {
            return "const (" + expression(item.operand) + ")";
        } else if constexpr (std::is_same_v<T, Scope>) {
            const bool compiletime = item.in_bindings && (item.compiletime_bindings || const_arms);
            auto previous = std::exchange(const_arms, compiletime);
            auto output = block(item);
            const_arms = previous;
            return compiletime ? "const " + output : output;
        } else if constexpr (std::is_same_v<T, Space>) {
            return "space " + block(item.body);
        } else if constexpr (std::is_same_v<T, ConstScope>) {
            auto previous = std::exchange(const_arms, true);
            auto output = block(item.body);
            const_arms = previous;
            return "const " + output;
        } else if constexpr (std::is_same_v<T, Struct>) {
            return "struct " + block(item.body);
        } else if constexpr (std::is_same_v<T, Union>) {
            return "union " + block(item.body);
        } else if constexpr (std::is_same_v<T, Enum>) {
            auto variants = join(item.variants, ", ", [&](const auto& variant) {
                return variant.name.text + (variant.payload ?
                    "(" + expression(*variant.payload) + ")" : std::string{});
            });
            return "enum {" + variants + "}";
        } else if constexpr (std::is_same_v<T, StructInit>) {
            auto output = operand(item.type);
            if (output == "_") {
                auto inferred = type_path(parsent[item.type].span);
                if (!inferred.empty())
                    output = inferred;
                else if (!receiver.empty() && receiver != "_")
                    output = receiver;
            }
            if (!item.body)
                return output + "{" + expression_list(item.arguments, ", ") + "}";
            auto syntax = *item.body;
            if (item.fn_tail) {
                syntax.tail = item.fn_tail;
                syntax.statements.pop_back();
            }
            auto body = block(syntax);
            if (!item.arguments.empty()) {
                const auto arguments = expression_list(item.arguments, ", ");
                body.insert(1, arguments + ",");
            }
            return output + body;
        } else if constexpr (std::is_same_v<T, Fn>) {
            auto parameters = join(item.parameters, ", ", [&](const auto& parameter) {
                return (parameter.name ? parameter.name->text + ":" : std::string{}) + expression(parameter.type);
            });
            auto output = "fn(" + parameters + ")";
            auto result = item.result ? expression(*item.result) : std::string{};
            if (result.empty())
                if (auto value = entity(ref); ctx && value)
                    if (auto fn = std::get_if<islang::Fn>(&(*ctx)[*value])) {
                        auto type = std::get<FnType>((*ctx)[fn->signature]).result;
                        result = type_spelling(type);
                        if (std::holds_alternative<FnType>((*ctx)[type]) && !result.empty())
                            result = "(" + result + ")";
                    }
            if (!result.empty())
                output += (result.starts_with("::") ? ": " : ":") + result;
            if (item.body)
                output += " => " + expression(*item.body);
            return output;
        } else if constexpr (std::is_same_v<T, Form>) {
            auto parameters = join(item.parameters, ", ", [&](const auto& parameter) {
                auto term = constraint_spelling(parameter.constraint);
                return parameter.name.text + (term.starts_with("::") ? ": " : ":") + term;
            });
            auto output = "form<" + parameters + ">";
            auto term = item.result ? constraint_spelling(*item.result) : std::string{};
            if (term.empty())
                if (auto value = entity(ref); ctx && value)
                    if (auto form = std::get_if<islang::Form>(&(*ctx)[*value]); form && form->result) {
                        if (auto kind = std::get_if<Kind>(&(*ctx)[*form->result]))
                            term = "::Kinds::" + std::string(kind_member(*kind));
                        else
                            term = type_spelling(*form->result);
                    }
            if (!term.empty())
                output += term.starts_with("::") ? ": " + term : ":" + term;
            if (auto value = std::get_if<ParsentRef>(&item.body))
                return output + " => " + expression(*value);
            return output + " " + block(std::get<Scope>(item.body));
        } else if constexpr (std::is_same_v<T, FnFromProto>) {
            return operand(item.prototype) + " => " + expression(item.body);
        } else if constexpr (std::is_same_v<T, Call>) {
            return operand(item.callee) + "(" + expression_list(item.arguments, ", ") + ")";
        } else if constexpr (std::is_same_v<T, FormApplication>) {
            return operand(item.callee) + "<" + expression_list(item.arguments, ", ") + ">";
        } else if constexpr (std::is_same_v<T, Conditional>) {
            auto condition = expression(item.condition);
            auto arm = [&](auto value) {
                if (item.block_arms) {
                    if (const auto* scope = std::get_if<Scope>(&parsent[value].as); scope && !scope->label)
                        return block(*scope, true);
                }
                return expression(value);
            };
            auto output = item.block_arms ? "if " + condition : "if(" + condition + ")";
            output += " " + arm(item.consequent);
            if (item.alternative)
                output += " else " + arm(*item.alternative);
            return output;
        } else if constexpr (std::is_same_v<T, While>) {
            auto arm = [&](ParsentRef ref) {
                auto scope = std::get_if<Scope>(&parsent[ref].as);
                return scope && !scope->label && (item.block_arms || !item.condition) ?
                    block(*scope) : expression(ref);
            };
            auto body = arm(item.body);
            auto label = item.label ? expression(*item.label) : "";
            if (!item.condition)
                return "loop" + label + " " + body;
            auto condition = expression(*item.condition);
            auto output = item.block_arms ? "while" + label + " " + condition :
                "while" + label + "(" + condition + ")";
            output += " " + body;
            if (item.alternative)
                output += " else " + arm(*item.alternative);
            return output;
        } else if constexpr (std::is_same_v<T, Exit>) {
            std::string output;
            switch (item.kind) {
                case ExitKind::done:      output = "done"; break;
                case ExitKind::return_:   output = "return"; break;
                case ExitKind::break_:    output = "break"; break;
                case ExitKind::continue_: output = "continue"; break;
            }
            auto label = item.label ? expression(*item.label) :
                item.kind == ExitKind::done ? exit_label() : std::string{};
            if (!label.empty())
                output += ":" + label;
            if (item.value)
                output += " " + expression(*item.value);
            return output;
        } else if constexpr (std::is_same_v<T, Match>) {
            auto arms = join(item.arms, ",\n", [&](const auto& arm) {
                auto pattern = arm.variant ? expression(*arm.variant) : "_";
                if (arm.payload)
                    pattern += "(" + arm.payload->text + ")";
                else if (arm.variant)
                    pattern += "()";
                return indent(pattern + " => " + expression(arm.value));
            });
            return "match " + operand(item.subject) + " {\n" + arms + "\n}";
        }
    }, parsent[ref].as);
}

std::string Isprim::render_file() const {
    done_frames.push_back({&parsent.root, false});
    std::string body;
    for (const auto& item : parsent.root.statements)
        body += statement(item) + "\n";
    if (parsent.root.tail)
        body += expression(*parsent.root.tail) + "\n";
    done_frames.pop_back();
    if (auto label = exit_labels.find(&parsent.root); label != exit_labels.end())
        return label->second + " {\n" + indent(body) + "}\n";
    return body;
}

std::string Isprim::file(bool module) const {
    auto output = render_file();
    if (exit_labels.size() > 1) {
        // Discover the targets first, then number them in source order rather than transfer order.
        std::vector<const Scope*> scopes;
        for (const auto& [scope, label] : exit_labels)
            scopes.push_back(scope);
        const auto position = [&](const Scope* scope) {
            auto found = scope_positions.find(scope);
            return found != scope_positions.end() ? found->second :
                std::pair{parsent.nodes.size(), parsent.nodes.size()};
        };
        std::ranges::sort(scopes, [&](auto left, auto right) {
            const auto [left_begin, left_end] = position(left);
            const auto [right_begin, right_end] = position(right);
            return left_begin != right_begin ? left_begin < right_begin : left_end > right_end;
        });
        next_label = 0;
        for (auto scope : scopes)
            exit_labels[scope] = next_exit_label();
        output = render_file();
    }
    return (module ? "// isprim module\n" : "// isprim script\n") + output;
}
} // namespace islang::parser
