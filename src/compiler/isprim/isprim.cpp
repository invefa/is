#include "isprim.hpp"
#include "compiler/syntax/operators.hpp"
#include "compiler/compctx.hpp"
#include "compiler/source/sources.hpp"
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

// These constructors return a compent without creating runtime storage.
bool scoped_compent_constructor(const AstNodeAs& value) {
    return std::holds_alternative<Concept>(value) ||
           std::holds_alternative<PatternExpression>(value) ||
           std::holds_alternative<Type>(value) || std::holds_alternative<Struct>(value) ||
           std::holds_alternative<Enum>(value) || std::holds_alternative<Union>(value) ||
           std::holds_alternative<Space>(value) || std::holds_alternative<Form>(value) ||
           std::holds_alternative<Fn>(value) || std::holds_alternative<Literal>(value) ||
           std::holds_alternative<StringLiteral>(value);
}

// Exported forms may never be applied during emission. Use syntactic evidence
// when every local binding and the tail are known to produce pure compents.
void find_comptime_form_scopes(const Parsent& parsent, const Form& form,
                              std::set<ParsentRef>& scopes) {
    const auto* body = std::get_if<ParsentRef>(&form.body);
    if (!body)
        return;
    std::set<std::string> known;
    for (const auto& parameter : form.parameters) {
        if (auto kind = kind_reference(parsent, parameter.constraint)) {
            switch (*kind) {
                case Kind::type: case Kind::basetype: case Kind::structure: case Kind::tuple:
                case Kind::array: case Kind::union_: case Kind::enumeration: case Kind::fntype:
                case Kind::fnproto: case Kind::fn: case Kind::form: case Kind::space:
                case Kind::literal: case Kind::pattern: case Kind::concept_: case Kind::kind:
                    known.insert(parameter.name.text);
                    break;
                default:
                    break;
            }
        }
    }
    const auto ungroup = [&](ParsentRef ref) {
        while (const auto* group = std::get_if<Group>(&parsent[ref].as)) {
            if (!group->inner)
                break;
            ref = *group->inner;
        }
        return ref;
    };
    const auto pure = [&](ParsentRef ref) {
        const auto& value = parsent[ungroup(ref)].as;
        if (auto name = std::get_if<Name>(&value))
            return !name->builtin && known.contains(name->text);
        if (auto group = std::get_if<Group>(&value))
            return !group->inner;
        return scoped_compent_constructor(value);
    };
    std::vector<ParsentRef> chain;
    auto ref = ungroup(*body);
    while (const auto* local = std::get_if<Scope>(&parsent[ref].as)) {
        if (!local->in_bindings || !local->tail)
            return;
        for (const auto& entry : local->statements) {
            const auto* declaration = std::get_if<Declaration>(&entry);
            if (!declaration || !declaration->label || !pure(declaration->target))
                return;
            known.insert(declaration->label->text);
        }
        chain.push_back(ref);
        ref = ungroup(*local->tail);
    }
    if (!chain.empty() && pure(ref))
        scopes.insert(chain.begin(), chain.end());
}
} // namespace

Isprim::Isprim(const Parsent& parsent, const Compctx* ctx, const SemanticTrace* trace,
               Sugars sugars)
    : parsent(parsent), ctx(ctx), trace(trace), sugars(std::move(sugars)) {
    scope_positions.emplace(&parsent.root, std::pair<std::size_t, std::size_t>{0, 0});
    for (const auto& node : parsent.nodes) {
        if (auto name = std::get_if<Name>(&node.as))
            occupied_names.insert(name->text);
        const Scope* scope = std::get_if<Scope>(&node.as);
        if (auto constant = std::get_if<ConstScope>(&node.as))
            scope = &constant->body;
        else if (auto form = std::get_if<Form>(&node.as)) {
            form_ranges.push_back(node.span);
            scope = std::get_if<Scope>(&form->body);
            find_comptime_form_scopes(parsent, *form, deferred_comptime_scopes);
        }
        if (scope)
            scope_positions.emplace(scope, key(node.span));
    }
    if (!trace)
        return;
    for (const auto& item : trace->occurrences) {
        if (item.instantiated)
            continue;
        if (item.role == OccurrenceRole::binding)
            bindings.try_emplace(key(item.range), item.compent);
        if (item.role == OccurrenceRole::binding || item.role == OccurrenceRole::parameter)
            continue;
        resolved.try_emplace(key(item.range), item.compent);
        if (item.role == OccurrenceRole::reference && item.declaration)
            member_references.try_emplace(key(item.range), item.compent);
    }
}

std::optional<CompentRef> Isprim::resolved_compent(ParsentRef ref) const {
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
    const auto& compent = (*ctx)[type];
    if (auto base = std::get_if<Basetype>(&compent); base && is_number(base->type))
        return "::" + std::string(number_name(base->type));
    auto decorate = [&](CompentRef element, std::string suffix) {
        auto value = type_spelling(element, depth + 1);
        return value.empty() ? value : "(" + value + ")" + suffix;
    };
    if (auto pointer = std::get_if<islang::Pointer>(&compent))
        return decorate(pointer->target, "*");
    if (auto slice = std::get_if<islang::Slice>(&compent))
        return decorate(slice->element, "[]");
    if (auto array = std::get_if<Array>(&compent))
        return decorate(array->element, "[" + std::to_string(array->extent) + "i64]");
    if (auto sum = std::get_if<islang::Sum>(&compent)) {
        std::string alternatives;
        for (auto ref : sum->variants) {
            auto payload = std::get<islang::EnumVariant>((*ctx)[ref]).payload;
            auto spelling = type_spelling(payload, depth + 1);
            if (spelling.empty())
                return {};
            if (!alternatives.empty())
                alternatives += " | ";
            alternatives += std::holds_alternative<FnType>((*ctx)[payload])
                ? "(" + spelling + ")" : spelling;
        }
        return "(" + alternatives + ")";
    }
    if (auto tuple = std::get_if<islang::Tuple>(&compent); tuple && tuple->members.empty()) {
        std::string parts;
        for (auto ref : tuple->parts) {
            auto spelling = type_spelling(ref, depth + 1);
            if (spelling.empty())
                return {};
            if (!parts.empty())
                parts += ", ";
            parts += spelling;
        }
        return "(" + parts + (tuple->parts.size() == 1 ? ",)" : ")");
    }
    if (auto fn = std::get_if<FnType>(&compent)) {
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

static std::string kind_constraint_spelling(Kind kind) {
    if (auto keyword = kind_keyword(kind); !keyword.empty())
        return std::string(keyword);
    return "::Kinds::" + std::string(kind_member(kind));
}

static std::string constraint_suffix(const std::string& term) {
    return (term.starts_with("::") || keyword_kind(term) ? ": " : ":") + term;
}

std::string Isprim::inferred_constraint(const Declaration& declaration) const {
    auto binding = bindings.find(key(declaration.label->span));
    if (ctx && binding != bindings.end()) {
        if (auto kind = compent_kind(binding->second, *ctx))
            return kind_constraint_spelling(*kind);
    }
    return "_";
}

std::string Isprim::constraint_spelling(ParsentRef ref) const {
    if (auto kind = kind_reference(parsent, ref))
        return kind_constraint_spelling(*kind);
    if (auto value = resolved_compent(ref); ctx && value)
        if (const auto kind = constraint_kind(*value, *ctx))
            return kind_constraint_spelling(*kind);
    return expression(ref);
}

std::string Isprim::binding(const Declaration& declaration) const {
    std::string output = declaration.label->text;
    if (declaration.constraint) {
        const auto& constraint = *declaration.constraint;
        if (!constraint.term && retain(Sugar::use_constraint_omission))
            return output + " := " + expression(declaration.target);
        auto term = constraint.term ? constraint_spelling(*constraint.term) : inferred_constraint(declaration);
        output += constraint_suffix(term);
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
    if (auto import = std::get_if<Import>(&statement)) {
        const std::string prefix = import->exported ? "pub use " : "use ";
        if (const auto& name = import->fallback_name) {
            auto target = resolved_compent(import->space);
            if (!target) {
                // A deferred form can import a space or bind a non-space argument.
                emitted_sugars.insert(Sugar::inferred_binding_name);
            } else if (ctx && !std::holds_alternative<islang::Space>((*ctx)[*target]) &&
                       !retain(Sugar::inferred_binding_name)) {
                return prefix + binding(Declaration{*name, import->space, import->exported,
                    false, {}, BindingConstraint{}}) + ";";
            }
        }
        return prefix + expression(import->space) + ";";
    }
    if (auto assign = std::get_if<Assignment>(&statement))
        return expression(assign->lhs) + " " + assign->compound + "= " + expression(assign->rhs) + ";";
    if (auto control = std::get_if<Export>(&statement))
        return "#export(" + control->abi.text + ", " + expression(control->target) + ", " +
               expression(control->symbol) + ")";
    if (auto destructure = std::get_if<Destructure>(&statement))
        return std::string(destructure->region ? (destructure->mut ? "let mut " : "let ") : "use ") +
            "pattern " + expression(destructure->pattern) + " = " +
            expression(destructure->subject) + ";";
    const auto ref = std::get<DoStmt>(statement).value;
    auto output = expression(ref);
    if (trace && ctx && trace->scoped_compents.contains(key(parsent[ref].span)))
        if (auto result = resolved_compent(ref); result && !ctx->type_of_value(*result))
            output = "use pattern _ = " + output;
    return output + ";";
}

std::string Isprim::next_exit_label() const {
    std::string candidate;
    do {
        candidate = "__exit" + std::to_string(next_label++);
    } while (occupied_names.contains(candidate));
    return "@" + candidate;
}

std::string Isprim::label_operand(ParsentRef label) const {
    const auto* group = std::get_if<Group>(&parsent[label].as);
    if (group && group->inner) {
        const auto inner = *group->inner;
        const auto* retained = std::get_if<Retain>(&parsent[inner].as);
        if (retained && !retained->resolve &&
            std::holds_alternative<Name>(parsent[retained->operand].as))
            return expression(inner);
    }
    return expression(label);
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
            return label_operand(*frame->scope->label);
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
    if (scope.label) {
        auto label = label_operand(*scope.label);
        if (label.starts_with("("))
            label.insert(0, ":");
        return label + " " + output;
    }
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

std::string Isprim::region_type(ParsentRef ref) const {
    if (auto value = resolved_compent(ref); ctx && value)
        if (auto region = ctx->region_of(*value))
            if (auto spelling = type_spelling(region->type); !spelling.empty())
                return spelling;
    return std::string(type_path(parsent[ref].span));
}

std::string Isprim::fn_result(ParsentRef ref) const {
    if (auto value = resolved_compent(ref); ctx && value)
        if (auto fn = std::get_if<islang::Fn>(&(*ctx)[*value])) {
            auto type = std::get<FnType>((*ctx)[fn->signature]).result;
            auto spelling = type_spelling(type);
            if (spelling.empty())
                return std::string(type_path(parsent[ref].span));
            if (std::holds_alternative<FnType>((*ctx)[type]))
                return "(" + spelling + ")";
            return spelling;
        }
    return {};
}

std::string Isprim::form_result(ParsentRef ref) const {
    if (auto value = resolved_compent(ref); ctx && value)
        if (auto form = std::get_if<islang::Form>(&(*ctx)[*value]); form && form->result) {
            if (auto kind = constraint_kind(*form->result, *ctx))
                return kind_constraint_spelling(*kind);
            return type_spelling(*form->result);
        }
    return {};
}

std::string_view Isprim::number_suffix(ParsentRef ref) const {
    if (auto value = resolved_compent(ref); ctx && value)
        return number_name(ctx->value_type(*value));
    return {};
}

const Path* Isprim::implicit_owner(ParsentRef ref) const {
    while (const auto* group = std::get_if<Group>(&parsent[ref].as)) {
        if (!group->inner)
            return nullptr;
        ref = *group->inner;
    }
    if (const auto* path = std::get_if<Path>(&parsent[ref].as))
        if (const auto* base = std::get_if<Name>(&parsent[path->base].as); base && base->text == "_")
            return path;
    return nullptr;
}

bool Isprim::retain(Sugar sugar) const {
    if (!sugars.contains(sugar))
        return false;
    emitted_sugars.insert(sugar);
    return true;
}

std::vector<Diag> Isprim::check_sugars(const Sources& sources) const {
    std::vector<Diag> diagnostics;
    for (std::size_t i = 0; i < parsent.nodes.size(); ++i) {
        const auto& node = parsent.nodes[i];
        const auto& controls = sources.containing(node.span).controls;
        if (!controls.restricted)
            continue;
        auto require = [&](Sugar sugar, Span span, std::string_view primitive) {
            if (!controls.sugars.contains(sugar))
                diagnostics.push_back({DiagId::invalid_operation, span,
                    std::string(sugar_name(sugar)) + " requires #sugar; write " + std::string(primitive)});
        };
        const auto ref = ParsentRef{i};
        if (const auto* let = std::get_if<Let>(&node.as); let && !let->type) {
            if (auto type = region_type(ref); !type.empty())
                require(Sugar::let_type_omission, node.span, "let:" + type);
        } else if (const auto* dot = std::get_if<Dot>(&node.as)) {
            const auto& right = parsent[dot->rhs];
            const auto owner = type_path(right.span);
            if (const auto* path = implicit_owner(dot->rhs); path && !owner.empty())
                require(Sugar::field_owner_omission, right.span,
                        std::string(owner) + "::" +
                            join(path->names, "::", [](const Name& name) { return name.text; }));
            if (!enum_selector(*dot) && std::holds_alternative<Name>(right.as) &&
                member_references.contains(key(right.span)))
                require(Sugar::field_access, right.span, "an explicit selector");
        } else if (std::holds_alternative<Call>(node.as) && trace) {
            const auto selected = trace->enum_calls.find(key(node.span));
            if (selected != trace->enum_calls.end() && selected->second.saw_variant)
                require(Sugar::enum_variant_call, node.span, "an enum construction with '_.name = value'");
        } else if (const auto* fn = std::get_if<Fn>(&node.as); fn && !fn->result) {
            if (auto type = fn_result(ref); !type.empty())
                require(Sugar::fn_result_omission, node.span, "the result type " + type);
        } else if (const auto* form = std::get_if<Form>(&node.as); form && !form->result) {
            if (auto term = form_result(ref); !term.empty())
                require(Sugar::form_result_omission, node.span, "the result constraint " + term);
        } else if (const auto* literal = std::get_if<Literal>(&node.as); literal && !literal->suffix) {
            if (auto suffix = number_suffix(ref); !suffix.empty())
                require(Sugar::numeric_suffix_omission, node.span,
                        std::get<std::string>(literal->value) + std::string(suffix));
        } else if (const auto* construction = std::get_if<StructInit>(&node.as)) {
            const auto& target = parsent[construction->type];
            if (const auto* name = std::get_if<Name>(&target.as); name && name->text == "_")
                if (auto type = type_path(target.span); !type.empty())
                    require(Sugar::constructor_type_omission, target.span, type);
        }
    }
    return diagnostics;
}

bool Isprim::enum_selector(const Dot& syntax) const {
    const auto* subject = std::get_if<Name>(&parsent[syntax.lhs].as);
    if (!subject || subject->text != "_" || !ctx)
        return false;
    const auto member = member_references.find(key(parsent[syntax.rhs].span));
    return member != member_references.end() &&
           std::holds_alternative<islang::EnumVariant>((*ctx)[member->second]);
}

std::string Isprim::enum_call(const Call& syntax, const EnumCall& selection, Span span) const {
    const auto& variant = std::get<islang::EnumVariant>((*ctx)[selection.variant]);
    const auto& owner = std::get<islang::Enum>((*ctx)[variant.owner]);
    std::string type(type_path(parsent[syntax.callee].span));
    std::string name = owner.variants[variant.index].name;
    if (const auto* path = std::get_if<Path>(&parsent[syntax.callee].as); path && !path->names.empty()) {
        type = operand(path->base);
        for (std::size_t i = 0; i + 1 < path->names.size(); ++i)
            type += "::" + path->names[i].text;
        name = path->names.back().text;
    }
    if (type.empty())
        return {};
    std::string value;
    switch (selection.payload) {
        case EnumPayload::unit: value = "()"; break;
        case EnumPayload::single: value = expression(syntax.arguments.front()); break;
        case EnumPayload::tuple:
            value = "(" + expression_list(syntax.arguments, ", ") +
                (syntax.arguments.size() == 1 ? ",)" : ")");
            break;
        case EnumPayload::structure: {
            auto payload_type = type_path(span);
            value = std::string(payload_type.empty() ? "_" : payload_type) + "{" +
                expression_list(syntax.arguments, ", ") + "}";
            break;
        }
    }
    return type + "{ _." + name + " = " + value + " }";
}

std::string Isprim::dot(const Dot& syntax) const {
    auto left = operand(syntax.lhs);
    const auto& right = parsent[syntax.rhs];
    auto owner = type_path(right.span);
    if (auto name = std::get_if<Name>(&right.as)) {
        if (enum_selector(syntax))
            return left + "." + name->text;
        auto member = member_references.find(key(right.span));
        if (ctx && member != member_references.end()) {
            if (retain(Sugar::field_access))
                return left + "." + name->text;
            const auto& compent = (*ctx)[member->second];
            if (auto position = std::get_if<ArrayIndex>(&compent)) {
                if (auto index = ctx->integer_value(position->index.id))
                    return left + "." + std::to_string(*index) + "i32";
            }
            if (auto lhs = resolved_compent(syntax.lhs)) {
                if (auto tuple = std::get_if<islang::Tuple>(&(*ctx)[*lhs])) {
                    auto position = lookup(tuple->members, name->text);
                    if (auto index = position ? ctx->integer_value(*position) : std::nullopt)
                        return left + "." + std::to_string(*index) + "i32";
                }
            }
            if (owner.empty() || retain(Sugar::field_owner_omission))
                owner = "_";
            return left + "." + std::string(owner) + "::" + name->text;
        }
        return left + "." + name->text;
    }
    if (!owner.empty())
        if (const auto* path = implicit_owner(syntax.rhs)) {
            if (retain(Sugar::field_owner_omission))
                owner = "_";
            return left + "." + std::string(owner) + "::" +
                join(path->names, "::", [](const Name& item) { return item.text; });
        }
    return left + "." + expression(syntax.rhs);
}

std::string Isprim::subscript(ParsentRef ref) const {
    std::vector<ParsentRef> indices;
    const auto resolved_type = resolved_compent(ref);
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
                return kind_constraint_spelling(*kind);
            return item.builtin ? "::" + item.text : item.text;
        } else if constexpr (std::is_same_v<T, KindKeyword>) {
            return std::string(kind_keyword(item.kind));
        } else if constexpr (std::is_same_v<T, Literal>) {
            if (auto boolean = std::get_if<bool>(&item.value))
                return *boolean ? "true" : "false";
            auto output = std::get<std::string>(item.value);
            if (output.find('_') != std::string::npos && !retain(Sugar::numeric_separator))
                std::erase(output, '_');
            if (item.suffix)
                output += number_name(*item.suffix);
            else if (auto suffix = number_suffix(ref); !suffix.empty() &&
                     !retain(Sugar::numeric_suffix_omission))
                output += suffix;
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
            if (type.empty())
                type = region_type(ref);
            const bool omit_type = !item.type && !type.empty() && retain(Sugar::let_type_omission);
            if (!omit_type && type.starts_with("::"))
                result += " ";
            result += type.empty() || omit_type ? "_" : type;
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
            if (members == "*" && retain(Sugar::wildcard_selection))
                return operand(item.base) + "::*";
            return operand(item.base) + "::{" + members + "}";
        } else if constexpr (std::is_same_v<T, Group>) {
            return item.inner ? "(" + expression(*item.inner, receiver) + ")" : "()";
        } else if constexpr (std::is_same_v<T, Binary>) {
            return binary(item, 1);
        } else if constexpr (std::is_same_v<T, Assignment>) {
            return expression(item.lhs) + " " + item.compound + "= " + expression(item.rhs);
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
            else if (item.range && !retain(Sugar::slice_start_omission))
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
            const bool resolved_comptime = deferred_comptime_scopes.contains(ref) ||
                (trace && trace->scoped_compents.contains(key(parsent[ref].span)));
            const bool comptime = item.in_bindings && (item.comptime_bindings || const_arms || resolved_comptime);
            auto previous = std::exchange(const_arms, comptime);
            auto output = block(item);
            const_arms = previous;
            return comptime ? "const " + output : output;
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
            return "enum " + block(item.body);
        } else if constexpr (std::is_same_v<T, StructInit>) {
            auto output = operand(item.type);
            if (output == "_") {
                auto inferred = type_path(parsent[item.type].span);
                if (inferred.empty() && receiver != "_")
                    inferred = receiver;
                if (!inferred.empty() && !retain(Sugar::constructor_type_omission))
                    output = inferred;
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
            if (result.empty()) {
                result = fn_result(ref);
                if (!result.empty() && retain(Sugar::fn_result_omission))
                    result.clear();
            }
            if (!result.empty())
                output += (result.starts_with("::") ? ": " : ":") + result;
            if (item.body) {
                const auto* scope = std::get_if<Scope>(&parsent[*item.body].as);
                const bool block_body = scope && !scope->label && retain(Sugar::fn_block_body);
                output += (block_body ? " " : " => ") + expression(*item.body);
            }
            return output;
        } else if constexpr (std::is_same_v<T, Form>) {
            auto parameters = join(item.parameters, ", ", [&](const auto& parameter) {
                auto term = constraint_spelling(parameter.constraint);
                return parameter.name.text + constraint_suffix(term);
            });
            auto output = "form<" + parameters + ">";
            auto term = item.result ? constraint_spelling(*item.result) : std::string{};
            if (term.empty()) {
                term = form_result(ref);
                if (!term.empty() && retain(Sugar::form_result_omission))
                    term.clear();
            }
            if (!term.empty())
                output += constraint_suffix(term);
            if (auto value = std::get_if<ParsentRef>(&item.body))
                return output + " => " + expression(*value);
            return output + " " + block(std::get<Scope>(item.body));
        } else if constexpr (std::is_same_v<T, FnFromProto>) {
            return operand(item.prototype) + " => " + expression(item.body);
        } else if constexpr (std::is_same_v<T, Call>) {
            if (ctx && trace) {
                auto selected = trace->enum_calls.find(key(parsent[ref].span));
                if (selected != trace->enum_calls.end() && selected->second.saw_variant) {
                    if (const auto& choice = selected->second.selection;
                        choice && !retain(Sugar::enum_variant_call)) {
                        auto lowered = enum_call(item, *choice, parsent[ref].span);
                        if (!lowered.empty())
                            return "(" + lowered + ")";
                    }
                    emitted_sugars.insert(Sugar::enum_variant_call);
                } else if (selected == trace->enum_calls.end() && !resolved_compent(item.callee) &&
                           std::ranges::any_of(form_ranges, [&](Span form) {
                               const auto span = parsent[ref].span;
                               return form.begin <= span.begin && span.end <= form.end;
                           })) {
                    // Unapplied forms can receive a variant in a later compilation.
                    emitted_sugars.insert(Sugar::enum_variant_call);
                }
            }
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
            auto label = item.label ? label_operand(*item.label) : "";
            if (label.starts_with("("))
                label.insert(0, ":");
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
            auto label = item.label ? label_operand(*item.label) :
                item.kind == ExitKind::done ? exit_label() : std::string{};
            if (!label.empty())
                output += ":" + label;
            if (item.value)
                output += " " + expression(*item.value);
            return output;
        } else if constexpr (std::is_same_v<T, Match>) {
            auto arms = join(item.arms, ",\n", [&](const auto& arm) {
                return indent(expression(arm.pattern) + " => " + expression(arm.value));
            });
            return "match " + operand(item.subject) + " {\n" + arms + "\n}";
        } else if constexpr (std::is_same_v<T, PatternExpression>) {
            return "pattern " + expression(item.term);
        } else if constexpr (std::is_same_v<T, PatternTerm>) {
            using Syntax = PatternSyntax;
            switch (item.kind) {
                case Syntax::any: return "_";
                case Syntax::exact: {
                    const auto& form = parsent[*item.operand].as;
                    auto operand = expression(*item.operand);
                    // Lowered enum and union bodies can start with a use binding.
                    if (std::holds_alternative<Enum>(form) || std::holds_alternative<Union>(form))
                        return "@" + operand;
                    return operand;
                }
                case Syntax::constraint: {
                    const auto part = item.parts.front();
                    auto subject = expression(part);
                    if (const auto* inner = std::get_if<PatternTerm>(&parsent[part].as);
                        inner && inner->kind == Syntax::constraint)
                        subject = "(" + subject + ")";
                    return subject + ": " + expression(*item.operand);
                }
                case Syntax::capture: {
                    const auto part = item.parts.front();
                    if (const auto* term = std::get_if<PatternTerm>(&parsent[part].as)) {
                        if (term->kind == Syntax::any && retain(Sugar::pattern_capture_omission))
                            return "as " + item.name->text;
                        if (term->kind == Syntax::constraint) {
                            const auto* subject = std::get_if<PatternTerm>(&parsent[term->parts.front()].as);
                            if (subject && subject->kind == Syntax::any &&
                                retain(Sugar::pattern_capture_omission))
                                return "as " + item.name->text + ": " + expression(*term->operand);
                        }
                    }
                    return expression(part) + " as " + item.name->text;
                }
                case Syntax::either: return expression_list(item.parts, " | ");
                case Syntax::variant: return expression(*item.operand) + "(" +
                                             expression_list(item.parts, ", ") + ")";
                case Syntax::name_binding:
                    return "use " + expression(item.parts[0]) + " = " + expression(item.parts[1]);
                case Syntax::nominal:
                    return "type " + expression(item.parts.front());
                case Syntax::sum:
                    return "sum (" + expression_list(item.parts, ", ") +
                        (item.unordered ? (item.parts.empty() ? "..?" : ", ..?") : "") + ")";
                case Syntax::signature: {
                    const auto kind = *item.signature_kind;
                    const auto form = kind == Kind::form;
                    std::string out = form ? "form<" : "fn(";
                    for (std::size_t i = 0; i < item.fields.size(); ++i) {
                        if (i)
                            out += ", ";
                        if (!item.fields[i].text.empty())
                            out += item.fields[i].text + ": ";
                        out += expression(item.parts[i]);
                    }
                    out += form ? ">" : ")";
                    if (item.parts.size() > item.fields.size())
                        out += ": " + expression(item.parts.back());
                    if (kind == Kind::fn)
                        out += " { ... }";
                    return out;
                }
                case Syntax::concept_structure: {
                    std::vector<std::string> requirements;
                    for (std::size_t i = 0; i < item.relations.size(); ++i)
                        requirements.push_back(expression(item.parts[2 * i]) +
                            (item.relations[i] ? " <=> " : " => ") + expression(item.parts[2 * i + 1]));
                    if (!item.gaps.empty())
                        requirements.emplace_back("...");
                    auto text = join(requirements, ", ", [](const auto& part) { return part; });
                    return text.empty() ? "concept {}" : "concept { " + text + " }";
                }
                case Syntax::scope: return "{ ... }";
                case Syntax::constscope: return "const { ... }";
                case Syntax::literal: return "const _";
                case Syntax::region: return std::string(item.writable ? "let mut: " : "let: ") +
                    (item.parts.empty() ? "_" : expression(item.parts.front()));
                case Syntax::structure:
                case Syntax::bindings:
                case Syntax::tuple:
                case Syntax::array: {
                    const bool bindings = item.kind == Syntax::bindings;
                    const bool tuple = item.kind == Syntax::tuple;
                    const bool array = item.kind == Syntax::array;
                    const auto separator = bindings ? "; " : ", ";
                    std::vector<std::string> entries;
                    for (std::size_t i = 0; i <= item.parts.size(); ++i) {
                        if (std::ranges::binary_search(item.gaps, i))
                            entries.emplace_back("...");
                        if (i == item.parts.size())
                            break;
                        auto part = expression(item.parts[i]);
                        if (!item.fields.empty() && !item.fields[i].text.empty()) {
                            const auto& field = item.fields[i].text;
                            if (bindings) {
                                auto constraint = item.binding_constraints[i];
                                part = "use " + field + (constraint ? ": " + expression(*constraint) : "") +
                                       " = " + part;
                            } else {
                                part = field + ": " + part;
                            }
                        }
                        if (!item.tuple_selectors.empty()) {
                            const auto& selector = item.tuple_selectors[i];
                            if (selector.name)
                                part = selector.name->text + ": " + part;
                            else if (selector.pattern)
                                part = expression(*selector.pattern) + ": " + part;
                        }
                        entries.push_back(std::move(part));
                    }
                    if (item.unordered)
                        entries.emplace_back("..?");
                    auto text = join(entries, separator, [](const auto& part) { return part; });
                    if (bindings && !entries.empty() && entries.back() != "..." && entries.back() != "..?")
                        text += ";";
                    if (tuple && item.parts.size() == 1 && entries.size() == 1)
                        text += ",";
                    if (tuple)
                        return "(" + text + ")";
                    if (array)
                        return "[" + text + "]";
                    auto head = bindings ? std::string(kind_keyword(*item.binding_kind)) :
                                item.operand ? expression(*item.operand) : "struct";
                    return head + (text.empty() ? " {}" : " { " + text + " }");
                }
                case Syntax::array_type:
                case Syntax::slice_type: {
                    const auto part = item.parts.front();
                    auto base = expression(part);
                    const auto* term = std::get_if<PatternTerm>(&parsent[part].as);
                    if (term && term->kind != Syntax::any && term->kind != Syntax::exact)
                        base = "(" + base + ")";
                    return base + "[" + (item.kind == Syntax::array_type ? expression(item.parts[1]) : "") + "]";
                }
                case Syntax::expr:
                    return item.parts.empty() ? "expr _" :
                        "expr (" + expression(item.parts.front()) + ")";
                case Syntax::expr_operation: {
                    auto grouped = [&](ParsentRef part) {
                        auto text = expression(part);
                        return std::holds_alternative<Group>(parsent[part].as) ? text : "(" + text + ")";
                    };
                    if (item.operation == "arguments") {
                        std::vector<std::string> arguments;
                        for (std::size_t i = 0; i <= item.parts.size(); ++i) {
                            if (std::ranges::binary_search(item.gaps, i))
                                arguments.emplace_back("...");
                            if (i < item.parts.size())
                                arguments.push_back(expression(item.parts[i]));
                        }
                        if (item.unordered)
                            arguments.emplace_back("..?");
                        return "(" + join(arguments, ", ", [](const auto& part) { return part; }) + ")";
                    }
                    auto left = grouped(item.parts[0]);
                    if (item.operation == "(")
                        return left + expression(item.parts[1]);
                    if (item.operation == "[")
                        return left + "[" + expression(item.parts[1]) + "]";
                    if (item.operation == ".")
                        return left + "." + grouped(item.parts[1]);
                    return left + " " + item.operation + " " + grouped(item.parts[1]);
                }
            }
            return {};
        } else if constexpr (std::is_same_v<T, Concept>) {
            auto requirements = join(item.requirements, ",\n", [&](const auto& requirement) {
                return indent(expression(requirement.subject) +
                    (requirement.exact ? " <=> " : " => ") + expression(requirement.constraint));
            });
            return "concept {\n" + requirements + "\n}";
        }
    }, parsent[ref].as);
}

std::string Isprim::render_file() const {
    done_frames.push_back({&parsent.root, false});
    std::string body;
    const auto& statements = parsent.root.statements;
    for (std::size_t i = 0; i < statements.size(); ++i) {
        const auto* binding = std::get_if<Declaration>(&statements[i]);
        const auto* control = i + 1 < statements.size() ? std::get_if<Export>(&statements[i + 1]) : nullptr;
        if (control && control->shorthand && binding && binding->label &&
            std::holds_alternative<Fn>(parsent[binding->target].as) &&
            sugars.contains(Sugar::named_entity) && retain(Sugar::export_shorthand)) {
            retain(Sugar::named_entity);
            // A named fn in the shorthand always expands to this adjacent pair.
            auto definition = expression(binding->target);
            definition.insert(2, " " + binding->label->text);
            body += "#export(" + control->abi.text + ") ";
            if (binding->exported)
                body += "pub ";
            body += definition + ";\n";
            ++i;
        } else {
            body += statement(statements[i]) + "\n";
        }
    }
    if (parsent.root.tail)
        body += expression(*parsent.root.tail) + "\n";
    done_frames.pop_back();
    return body;
}

std::string Isprim::file(bool module) const {
    emitted_sugars.clear();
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
        emitted_sugars.clear();
        output = render_file();
    }
    std::string header = module ? "#isprim(module" : "#isprim(script";
    if (parsent.root.label)
        header += ", " + expression(*parsent.root.label);
    else if (auto label = exit_labels.find(&parsent.root); label != exit_labels.end())
        header += ", " + label->second;
    header += ")\n";
    if (!emitted_sugars.empty())
        header += "#sugar([" + join(emitted_sugars, ", ", sugar_name) + "])\n";
    return header + output;
}
} // namespace islang::parser
