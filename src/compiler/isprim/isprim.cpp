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

std::string field_place(std::string_view receiver, std::string_view owner, std::string_view field) {
    auto output = std::string(receiver) + ".";
    if (!owner.empty())
        output += std::string(owner) + "::";
    return output + std::string(field);
}

std::string assignment(std::string lhs, std::string rhs, std::string_view compound = {}) {
    return std::move(lhs) + " " + std::string(compound) + "= " + std::move(rhs) + ";";
}

std::string sum_list(std::string items) {
    if (items.starts_with('|'))
        items.insert(items.begin(), ' ');
    if (items.ends_with('|'))
        items += ' ';
    return "|" + items + "|";
}

// These constructors return a compent without creating runtime storage.
bool scoped_compent_constructor(const AstNodeAs& value) {
    return std::holds_alternative<Concept>(value) ||
           std::holds_alternative<PattExpression>(value) ||
           std::holds_alternative<Type>(value) || std::holds_alternative<BarList>(value) ||
           std::holds_alternative<Struct>(value) ||
           std::holds_alternative<Enum>(value) || std::holds_alternative<Union>(value) ||
           std::holds_alternative<Space>(value) || std::holds_alternative<Form>(value) ||
           std::holds_alternative<Fn>(value) || std::holds_alternative<Literal>(value) ||
           std::holds_alternative<StringLiteral>(value);
}

// Exported forms may never be applied during emission. Use syntactic evidence
// when every local binding and the tail are known to produce pure compents.
void find_comptime_form_scopes(const Parsent& parsent, const Form& form,
                              std::set<ParsentRef>& scopes) {
    const auto* expression = std::get_if<ParsentRef>(&form.body);
    const auto body = expression ? std::optional{*expression} : std::get<Scope>(form.body).tail;
    if (!body)
        return;
    std::set<std::string> known;
    for (const auto& parameter : form.parameters)
        known.insert(parameter.name.text);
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
            return name->builtin || known.contains(name->text);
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
    if (!chain.empty() &&
        (pure(ref) || std::holds_alternative<Name>(parsent[ref].as) ||
         std::holds_alternative<Path>(parsent[ref].as)))
        scopes.insert(chain.begin(), chain.end());
}
} // namespace

Isprim::Isprim(const Parsent& parsent, const Compctx* ctx, const SemanticTrace* trace,
               Sugars sugars)
    : parsent(parsent), ctx(ctx), trace(trace), sugars(std::move(sugars)) {
    for (std::size_t i = 0; i < parsent.nodes.size(); ++i) {
        const auto& node = parsent.nodes[i];
        const auto ref = ParsentRef{i};
        if (auto name = std::get_if<Name>(&node.as))
            occupied_names.insert(name->text);
        if (auto form = std::get_if<Form>(&node.as)) {
            form_ranges.push_back(node.span);
            find_comptime_form_scopes(parsent, *form, deferred_comptime_scopes);
            if (const auto* value = std::get_if<ParsentRef>(&form->body)) {
                auto& body = expression_bodies[ref];
                body.tail = *value;
                if (auto local = std::get_if<Scope>(&parsent[*value].as);
                    local && local->in_bindings && !local->demand_regions) {
                    body = *local;
                    body.in_bindings.reset();
                    body.introduces_done = true;
                }
            }
        } else if (auto fn = std::get_if<Fn>(&node.as); fn && fn->body) {
            const auto* written = std::get_if<Scope>(&parsent[*fn->body].as);
            if (!written || !written->introduces_done || written->label) {
                auto& body = expression_bodies[ref];
                body.tail = *fn->body;
            }
        } else if (auto proto = std::get_if<FnFromProto>(&node.as)) {
            auto& body = expression_bodies[ref];
            body.tail = proto->body;
        }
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
    if (type == Compctx::never_type)
        return "()!";
    if (type == Compctx::bool_type)
        return "::bool";
    if (type == Compctx::str_type)
        return "::str";
    const auto& compent = (*ctx)[type];
    if (auto base = type_if<islang::BaseType>(&compent);
        base && (is_number(base->type) || base->type == ValueType::character))
        return "::" + ctx->describe_type(type);
    auto decorate = [&](CompentRef element, std::string suffix) {
        auto value = type_spelling(element, depth + 1);
        return value.empty() ? value : "(" + value + ")" + suffix;
    };
    if (auto pointer = type_if<islang::Pointer>(&compent)) {
        auto target = decorate(pointer->target, "*");
        return pointer->writable && !target.empty() ? "mut " + target : target;
    }
    if (auto slice = type_if<islang::Slice>(&compent))
        return decorate(slice->element, "[]");
    if (auto array = type_if<islang::Array>(&compent)) {
        auto extent = array->index_enum ? type_spelling(*array->index_enum, depth + 1)
                                        : std::to_string(array->extent) + "i64";
        return extent.empty() ? extent : decorate(array->element, "[" + extent + "]");
    }
    if (auto sum = type_if<islang::SumType>(&compent)) {
        std::string alternatives;
        for (auto ref : sum->variants) {
            auto payload = std::get<islang::EnumVariant>((*ctx)[ref]).payload;
            auto spelling = type_spelling(payload, depth + 1);
            if (spelling.empty())
                return {};
            if (!alternatives.empty())
                alternatives += " | ";
            alternatives += has_type<islang::FnType>((*ctx)[payload])
                ? "(" + spelling + ")" : spelling;
        }
        return "(" + alternatives + ")";
    }
    if (auto tuple = type_if<islang::Tuple>(&compent)) {
        std::string parts;
        for (std::size_t i = 0; i < tuple->parts.size(); ++i) {
            auto spelling = type_spelling(tuple->parts[i], depth + 1);
            if (spelling.empty())
                return {};
            if (!parts.empty())
                parts += ", ";
            for (const auto& member : tuple->members)
                if (ctx->integer_value(member.target) == static_cast<std::int64_t>(i)) {
                    parts += member.name + (spelling.starts_with("::") ? ": " : ":");
                    break;
                }
            // A bare ()! in a tuple list expands zero items.
            parts += tuple->parts[i] == Compctx::never_type ? "(" + spelling + ")" : spelling;
        }
        return "(" + parts + (tuple->parts.size() == 1 && tuple->members.empty() ? ",)" : ")");
    }
    if (auto fn = type_if<islang::FnType>(&compent)) {
        std::string parameters;
        for (std::size_t i = 0; i < fn->parameters.size(); ++i) {
            auto spelling = type_spelling(fn->parameters[i], depth + 1);
            if (spelling.empty())
                return {};
            if (!parameters.empty())
                parameters += ", ";
            parameters += spelling;
            if (fn->repeated == i)
                parameters += " ...";
        }
        if (fn->tail == ParameterTail::rest)
            parameters += parameters.empty() ? "..." : ", ...";
        auto result = type_spelling(fn->result, depth + 1);
        if (has_type<islang::FnType>((*ctx)[fn->result]) && !result.empty())
            result = "(" + result + ")";
        return result.empty() ? result : "fn(" + parameters + "): " + result;
    }
    return {};
}

static std::string kind_constraint_spelling(Kind kind) {
    if (kind == Kind::literal)
        return "patt const _";
    if (auto keyword = kind_keyword(kind); !keyword.empty())
        return "patt " + std::string(keyword);
    return "::Kinds::" + std::string(kind_member(kind));
}

static std::string constraint_suffix(const std::string& term) {
    return (term.starts_with("::") || term.starts_with("patt ") || keyword_kind(term) ? ": " : ":") + term;
}

std::string Isprim::inferred_constraint(const Declaration& declaration) const {
    if (!declaration.label)
        return "_";
    auto binding = bindings.find(key(declaration.label->span));
    if (ctx && binding != bindings.end()) {
        if (auto kind = compent_kind(binding->second, *ctx))
            return kind_constraint_spelling(*kind);
    }
    return "_";
}

std::string Isprim::constraint_spelling(ParsentRef ref) const {
    if (const auto* tuple = std::get_if<Tuple>(&parsent[ref].as);
        tuple && tuple->pack && tuple->parts.empty())
        return "patt <>";
    if (auto kind = kind_reference(parsent, ref))
        return kind_constraint_spelling(*kind);
    if (auto value = resolved_compent(ref); ctx && value)
        if (const auto kind = constraint_kind(*value, *ctx))
            return kind_constraint_spelling(*kind);
    return expression(ref);
}

std::string Isprim::binding(const Declaration& declaration) const {
    std::string output = declaration.computed_name ? "(" + expression(*declaration.computed_name) + ")!"
                                                   : declaration.label->text;
    if (declaration.overload || (declaration.named_callable && trace &&
        trace->named_overloads.contains(key(declaration.label->span)))) {
        if (binary_precedence(output))
            output = "(" + output + ")";
        return output + " => " + expression(declaration.target);
    }
    if (declaration.constraint) {
        const auto& constraint = *declaration.constraint;
        if (!constraint.term && retain(Sugar::use_constraint_omission))
            return output + " := " + expression(declaration.target);
        auto term = constraint.term ? constraint_spelling(*constraint.term) :
                    in_const_loop ? "_" : inferred_constraint(declaration);
        output += constraint_suffix(term);
    }
    return output + " = " + expression(declaration.target);
}

std::string Isprim::statement(const Statement& statement) const {
    if (auto declaration = std::get_if<Declaration>(&statement)) {
        if (declaration->operator_pattern)
            return std::string(declaration->exported ? "pub use patt" : "use patt") +
                expression(*declaration->operator_pattern) + " => " + expression(declaration->target) + ";";
        if (!declaration->label && !declaration->computed_name)
            return expression(declaration->target) + ";";
        if (declaration->expand_members &&
            (declaration->label->text == "_" || !trace ||
             !trace->member_expansions.contains(declaration->label->span.begin) ||
             retain(Sugar::member_expansion))) {
            emitted_sugars.insert(Sugar::member_expansion);
            const auto& let = std::get<Let>(parsent[declaration->target].as);
            return std::string(declaration->exported ? "pub " : "") +
                declaration->label->text + "!: " + expression(*let.type) + ";";
        }
        std::string prefix;
        if (declaration->injected)
            prefix += "pub ";
        if (declaration->exported)
            prefix += "pub ";
        if (declaration->is_static) {
            const auto& let = std::get<Let>(parsent[declaration->target].as);
            std::string output = prefix + "static ";
            if (let.mut)
                output += "mut ";
            output += declaration->label->text;
            output += ":";
            output += let.type ? expression(*let.type) : "_";
            if (let.initial)
                output += " = " + expression(*let.initial);
            return output + ";";
        }
        return prefix + "use " + binding(*declaration) + ";";
    }
    if (auto import = std::get_if<Import>(&statement)) {
        std::string prefix;
        if (import->injected)
            prefix += "pub ";
        if (import->exported)
            prefix += "pub ";
        prefix += "use ";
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
    if (auto assign = std::get_if<Assignment>(&statement)) {
        auto rhs = expression(assign->rhs);
        if (assign->field_initializer) {
            if (!dot_selection(assign->lhs) || sugars.contains(Sugar::field_initializer)) {
                emitted_sugars.insert(Sugar::field_initializer);
                const auto& dot = std::get<Dot>(parsent[assign->lhs].as);
                const auto& name = std::get<Name>(parsent[dot.rhs].as);
                return name.text + ": " + rhs + ";";
            }
        }
        return assignment(expression(assign->lhs), std::move(rhs), assign->compound);
    }
    if (auto control = std::get_if<Export>(&statement))
        return "#export(" + control->abi.text + ", " + expression(control->target) + ", " +
               expression(control->symbol) + ")";
    const auto& step = std::get<DoStmt>(statement);
    if (step.deferred)
        return "defer " + expression(step.value) + ";";
    const auto ref = step.value;
    if (step.expand_fields && trace && trace->expansions.contains(ref)) {
        const auto source = std::get<Solve>(parsent[ref].as).operand;
        if (!retain(Sugar::boundary_expansion)) {
            if (const auto* field = std::get_if<SemanticTrace::FieldExpansion>(&trace->expansions.at(ref))) {
                const auto& plan = *field;
                if (plan.fields.empty())
                    return expression(source) + ";";
                auto temporary = temporary_name();
                auto text = "use " + temporary + ": patt let = let: " + plan.type + " = " + expression(source) + ";";
                for (const auto& field : plan.fields)
                    text += "\n" + assignment(field_place("_", plan.type, field),
                                              field_place(temporary, plan.type, field));
                return text;
            }
        }
        emitted_sugars.insert(Sugar::boundary_expansion);
        return expression(ref) + ";";
    }
    auto output = expression(ref);
    if (step.injected)
        return "pub " + output + ";";
    if (trace && ctx && trace->scoped_compents.contains(key(parsent[ref].span)))
        if (auto result = resolved_compent(ref); result && !ctx->type_of_value(*result))
            output = "use patt _ = " + output;
    return output + ";";
}

std::string Isprim::temporary_name() const {
    std::string name;
    do {
        name = "__spread" + std::to_string(++next_spread);
    } while (!occupied_names.insert(name).second);
    return name;
}

std::string Isprim::block(const Scope& scope, bool inserted, Tail tail_kind,
                          std::string_view leading_statements) const {
    const bool transparent = !scope.introduces_done && (inserted || scope.in_bindings.has_value());
    std::string output = "{";
    if (!leading_statements.empty() || !scope.statements.empty() || scope.tail || tail_kind == Tail::construction) {
        output += "\n";
        if (!leading_statements.empty())
            output += indent(leading_statements) + "\n";
        for (const auto& item : scope.statements) {
            auto rendered = statement(item);
            if (tail_kind == Tail::construction)
                if (const auto* stmt = std::get_if<DoStmt>(&item))
                    if (const auto* exit = std::get_if<Exit>(&parsent[stmt->value].as);
                        exit && exit->kind == ExitKind::done && !exit->value && rendered.ends_with(';'))
                        rendered.insert(rendered.size() - 1, " <>");
            output += indent(rendered) + "\n";
        }
        for (const auto& item : scope.statements) {
            const auto* decl = std::get_if<Declaration>(&item);
            if (!decl || !decl->expand_members || decl->label->text == "_" || !trace ||
                sugars.contains(Sugar::member_expansion))
                continue;
            auto expansion = trace->member_expansions.find(decl->label->span.begin);
            if (expansion == trace->member_expansions.end())
                continue;
            const auto& let = std::get<Let>(parsent[decl->target].as);
            auto type = expression(*let.type);
            for (const auto& [name, relative, exported] : expansion->second)
                output += indent(std::string(exported ? "pub use " : "use ") + name +
                    (relative ? ": ::Kinds::Expr = " : " = ") +
                    (relative ? decl->label->text + "." : "") + type + "::" + name + ";") + "\n";
        }
        if (scope.tail) {
            auto tail = expression(*scope.tail);
            if (tail_kind == Tail::compent) {
                auto name = temporary_name();
                output += indent("use " + name + " = " + tail + ";") + "\n";
                tail = "@:" + name;
            } else if (tail_kind == Tail::grouped)
                tail = "(" + tail + ")";
            if (tail_kind == Tail::construction && !std::holds_alternative<Exit>(parsent[*scope.tail].as))
                tail = "done " + tail + ";";
            output += indent(tail) + "\n";
        } else if (tail_kind == Tail::construction) {
            const auto* last = scope.statements.empty() ? nullptr : std::get_if<DoStmt>(&scope.statements.back());
            const auto* exit = last ? std::get_if<Exit>(&parsent[last->value].as) : nullptr;
            if (!exit || exit->kind != ExitKind::done)
                output += indent("done <>;") + "\n";
        }
    }
    output += "}";
    if (scope.label)
        return expression(*scope.label) + " " + output;
    if (transparent)
        return "@_ " + output;
    return output;
}

std::string Isprim::scoped_regions(const Scope& scope, Span range) const {
    if (!trace || !scope.tail)
        return {};
    const auto first = scope.statements.begin();
    const auto end = first + *scope.in_bindings;
    const bool dependent = std::ranges::any_of(form_ranges, [&](Span form) {
        return form.begin <= range.begin && range.end <= form.end;
    });
    auto observed = [&](auto& sites) {
        return std::any_of(first, end, [&](const Statement& item) {
            const auto* decl = std::get_if<Declaration>(&item);
            return decl && sites.contains(key(parsent[decl->target].span));
        });
    };
    const bool unused = observed(trace->unused_scoped_regions);
    const bool used = observed(trace->used_scoped_regions);
    if (!dependent && !(unused && used))
        return {};
    if (!dependent && !contains_exit(range)) {
        std::string output = "const {\n";
        for (auto item = first; item != end; ++item)
            output += indent(statement(*item)) + "\n";
        Scope continuation = scope;
        continuation.statements.erase(continuation.statements.begin(),
                                      continuation.statements.begin() + *scope.in_bindings);
        return output + indent(block(continuation)) + "\n}";
    }
    std::vector<std::string> declarations;
    for (auto item = first; item != end; ++item) {
        const auto* decl = std::get_if<Declaration>(&*item);
        if (!decl || !decl->label)
            return {};
        const auto* region = std::get_if<Let>(&parsent[decl->target].as);
        if (!region)
            return {};
        auto type = region->type ? expression(*region->type) : region_type(decl->target);
        auto text = std::string(region->mut ? "mut " : "") + decl->label->text;
        if (!type.empty())
            text += constraint_suffix(type);
        if (region->initial)
            text += " = " + expression(*region->initial);
        declarations.push_back(std::move(text));
    }
    emitted_sugars.insert(Sugar::named_region);
    emitted_sugars.insert(Sugar::binding_list);
    emitted_sugars.insert(Sugar::scoped_binding);
    std::string tail;
    if (end == scope.statements.end()) {
        tail = expression(*scope.tail);
    } else {
        Scope continuation = scope;
        continuation.statements.erase(continuation.statements.begin(),
                                      continuation.statements.begin() + *scope.in_bindings);
        continuation.in_bindings.reset();
        tail = block(continuation, true);
    }
    return "(let { " + join(declarations, ", ", [](const auto& item) { return item; }) +
           " } in " + tail + ")";
}

bool Isprim::contains_exit(Span range) const {
    return std::ranges::any_of(parsent.nodes, [&](const AstNode& node) {
        return range.begin <= node.span.begin && node.span.end <= range.end &&
               std::holds_alternative<Exit>(node.as);
    });
}

std::vector<TuplePart> Isprim::expanded_parts(const std::vector<TuplePart>& parts, bool pack) const {
    std::vector<TuplePart> result;
    for (const auto& part : parts) {
        const auto& node = parsent[part.operand];
        if (const auto* spread = std::get_if<Solve>(&node.as);
            spread && trace && trace->expansions.contains(part.operand)) {
            if (!retain(Sugar::boundary_expansion) && !part.name) {
                auto ref = spread->operand;
                while (const auto* group = std::get_if<Group>(&parsent[ref].as)) {
                    if (!group->inner)
                        break;
                    ref = *group->inner;
                }
                if (const auto* inner = std::get_if<Tuple>(&parsent[ref].as); inner && inner->pack == pack) {
                    auto children = expanded_parts(inner->parts, pack);
                    result.insert(result.end(), children.begin(), children.end());
                    continue;
                }
                if (const auto* group = std::get_if<Group>(&parsent[ref].as); !pack && group && !group->inner)
                    continue;
            }
        }
        result.push_back(part);
    }
    return result;
}

std::string Isprim::application(ParsentRef callee, const std::vector<ParsentRef>& arguments,
                                bool pack, bool expanding) const {
    std::vector<TuplePart> parts;
    for (auto argument : arguments)
        parts.push_back({{}, argument});
    return list(parts, pack, callee, expanding);
}

std::string Isprim::list(const std::vector<TuplePart>& entries, bool pack,
                         std::optional<ParsentRef> callee, bool expanding) const {
    const auto parts = expanded_parts(entries, pack);
    std::optional<std::size_t> last_expansion;
    std::vector<const SemanticTrace::ListExpansion*> plans(parts.size());
    bool runtime = false;
    bool retained_expansion = false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        if (!std::holds_alternative<Solve>(parsent[part.operand].as))
            continue;
        const auto span = parsent[part.operand].span;
        const bool dependent = std::ranges::any_of(form_ranges, [&](Span form) {
            return form.begin <= span.begin && span.end <= form.end;
        });
        const bool expanded = trace && trace->expansions.contains(part.operand);
        if (!expanded && (!dependent || resolved_compent(part.operand)))
            continue;
        if (expanding || !expanded || dependent || part.name || retain(Sugar::boundary_expansion)) {
            emitted_sugars.insert(Sugar::boundary_expansion);
            retained_expansion = true;
            continue;
        }
        auto plan = std::get_if<SemanticTrace::ListExpansion>(&trace->expansions.at(part.operand));
        if (!plan) {
            emitted_sugars.insert(Sugar::boundary_expansion);
            retained_expansion = true;
            continue;
        }
        plans[i] = plan;
        last_expansion = i;
        runtime |= plans[i]->runtime_type.has_value();
    }
    if (retained_expansion && last_expansion) {
        last_expansion.reset();
        std::ranges::fill(plans, nullptr);
    }

    std::string steps;
    auto stage = [&](ParsentRef ref, std::string value, std::optional<CompentRef> type = {}) {
        if (runtime) {
            if (!type)
                if (auto compent = resolved_compent(ref))
                    type = ctx->type_of_value(*compent);
            if (type == Compctx::unit) {
                steps += indent(value + ";") + "\n";
                return std::string("()");
            }
        }
        auto name = temporary_name();
        auto binding = "use " + name;
        if (runtime) {
            auto spelling = type ? type_spelling(*type) : std::string{};
            if (spelling.empty())
                spelling = type_path(parsent[ref].span);
            if (spelling.empty()) {
                emitted_sugars.insert(Sugar::let_type_omission);
                spelling = "_";
            }
            binding += ": patt let = let: " + spelling;
        }
        steps += indent(binding + " = " + value + ";") + "\n";
        return name;
    };
    auto target = callee ? operand(*callee) : std::string{};
    if (expanding)
        target += "!";
    if (callee && last_expansion) {
        const auto compent = resolved_compent(*callee);
        const auto* fn = compent ? std::get_if<islang::Fn>(&(*ctx)[*compent]) : nullptr;
        if (!fn || !fn->builtin)
            target = stage(*callee, target);
    }
    std::vector<std::string> values;
    bool named = false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        if (auto plan = plans[i]) {
            const auto source = std::get<Solve>(parsent[part.operand].as).operand;
            const auto saved = stage(source, expression(source), plan->runtime_type);
            for (std::size_t j = 0; j < plan->names.size(); ++j) {
                const auto& name = plan->names[j];
                named |= !callee && !name.empty();
                values.push_back((name.empty() || callee ? std::string{} : name + ":") +
                    saved + "." + std::to_string(j) + "i32");
            }
        } else {
            auto value = expression(part.operand);
            if (last_expansion && i < *last_expansion &&
                !std::holds_alternative<Literal>(parsent[part.operand].as) &&
                !std::holds_alternative<StringLiteral>(parsent[part.operand].as))
                value = stage(part.operand, std::move(value));
            named |= !callee && part.name.has_value();
            values.push_back((!callee && part.name ? part.name->text + ":" : std::string{}) + value);
        }
    }
    auto contents = join(values, ", ", [](const auto& item) { return item; });
    auto result = pack ? target + (contents.starts_with("<") ? "< " : "<") + contents + ">" :
        target + "(" + contents +
        (!callee && values.size() == 1 && !named ? ",)" : ")");
    if (!last_expansion)
        return result;
    if (runtime)
        return "@_ {\n" + steps + indent(result) + "\n}";
    const auto name = temporary_name();
    return "const @_ {\n" + steps + indent("use " + name + " = " + result + ";") +
           "\n" + indent("@:" + name) + "\n}";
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
            auto type = type_as<islang::FnType>((*ctx)[fn->signature]).result;
            auto spelling = type_spelling(type);
            if (spelling.empty())
                return std::string(type_path(parsent[ref].span));
            if (has_type<islang::FnType>((*ctx)[type]))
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
            if (const auto* pattern = std::get_if<islang::Patt>(&(*ctx)[*form->result]);
                pattern && pattern->op == PattOp::pack && pattern->parts.empty() && pattern->gaps.empty())
                return "patt <>";
            return type_spelling(*form->result);
        }
    return {};
}

std::string_view Isprim::number_suffix(ParsentRef ref) const {
    if (auto value = resolved_compent(ref); ctx && value)
        return number_name(ctx->value_basetype(*value));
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
        const auto& file = sources.containing(node.span);
        const auto& controls = file.controls;
        // The contents of a lexical argument are parsed in its matcher's context.
        if (!controls.restricted || i < file.first_node || i >= file.end_node)
            continue;
        auto require = [&](Sugar sugar, Span span, std::string_view primitive) {
            if (!controls.sugars.contains(sugar))
                diagnostics.push_back({DiagId::invalid_operation, span,
                    std::string(sugar_name(sugar)) + " requires #sugar; write " + std::string(primitive)});
        };
        const auto ref = ParsentRef{i};
        if (trace && trace->expansions.contains(ref))
            require(Sugar::boundary_expansion, node.span, "separate list items");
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
            // A named initializer produces a Dot without a written selector operator.
            if (const auto* selection = dot_selection(ref);
                selection && !node.operators.empty() && selection->kind != SemanticTrace::SelectorKind::enum_variant)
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
        } else if (const auto* construction = std::get_if<BracedInit>(&node.as)) {
            const auto& target = parsent[construction->type];
            if (trace && trace->positional_structs.contains(construction->type))
                require(Sugar::positional_initializer, node.span, "explicit field assignments");
            if (const auto* name = std::get_if<Name>(&target.as); name && name->text == "_")
                if (auto type = type_path(target.span); !type.empty())
                    require(Sugar::constructor_type_omission, target.span, type);
        }
    }
    return diagnostics;
}

const SemanticTrace::DotSelection* Isprim::dot_selection(ParsentRef ref) const {
    if (trace)
        if (auto selection = trace->dot_selections.find(ref); selection != trace->dot_selections.end())
            return &selection->second;
    return nullptr;
}

std::optional<std::string> Isprim::positional_initializers(
    CompentRef type, std::string_view owner, const std::vector<ParsentRef>& arguments) const {
    const auto& structure = type_as<islang::Struct>((*ctx)[type]);
    std::vector<std::string_view> fields;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto binding = std::ranges::find_if(structure.members, [&](const Binding& candidate) {
            return candidate.target == structure.fields[i] && !candidate.name.empty();
        });
        if (binding == structure.members.end())
            return std::nullopt;
        fields.push_back(binding->name);
    }
    std::string output;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        if (i)
            output += "\n";
        output += assignment(field_place("_", owner.empty() ? "_" : owner, fields[i]),
                             expression(arguments[i]));
    }
    return output;
}

std::string Isprim::enum_call(const Call& syntax, const EnumCall& selection, Span span) const {
    const auto& variant = std::get<islang::EnumVariant>((*ctx)[selection.variant]);
    const auto& owner = type_as<islang::Enum>((*ctx)[variant.owner]);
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
            auto initializers = positional_initializers(variant.payload, payload_type, syntax.arguments);
            if (!initializers)
                return {};
            value = std::string(payload_type.empty() ? "_" : payload_type) +
                block(Scope{.introduces_done = false}, false, Tail::normal, *initializers);
            break;
        }
    }
    return type + "{ _." + name + " = " + value + " }";
}

std::string Isprim::dot(ParsentRef ref, const Dot& syntax) const {
    auto left = operand(syntax.lhs);
    const auto& right = parsent[syntax.rhs];
    auto owner = type_path(right.span);
    if (const auto* name = std::get_if<Name>(&right.as)) {
        using SelectorKind = SemanticTrace::SelectorKind;
        const auto* selection = dot_selection(ref);
        if (!selection || selection->kind == SelectorKind::enum_variant)
            return left + "." + name->text;
        if (selection->kind == SelectorKind::lexical)
            return left + ".(" + name->text + ")";
        if (retain(Sugar::field_access))
            return left + "." + name->text;
        if (selection->tuple_position)
            return left + "." + std::to_string(*selection->tuple_position) + "i32";
        if (owner.empty() || retain(Sugar::field_owner_omission))
            owner = "_";
        return field_place(left, owner, name->text);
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

static std::string spell_tokens(std::span<const Lexeme> tokens, bool lexical_envelope = false) {
    std::vector<bool> escaped(tokens.size());
    if (lexical_envelope) {
        std::vector<std::pair<std::string_view, std::size_t>> delimiters;
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const auto& spelling = tokens[i].spelling;
            if (auto close = closing_delimiter(spelling); !close.empty())
                delimiters.emplace_back(close, i);
            else if (is_closing_delimiter(spelling) && !delimiters.empty() &&
                     spelling == delimiters.back().first)
                delimiters.pop_back();
            else if (spelling == "$" || is_closing_delimiter(spelling))
                escaped[i] = true;
        }
        for (const auto& open : delimiters)
            escaped[open.second] = true;
    }
    std::string result;
    const Lexeme* previous = nullptr;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        if (previous && previous->span.end < token.span.begin)
            result += token.line == previous->line ? ' ' : '\n';
        if (escaped[i])
            result += '$';
        result += token.spelling;
        previous = &token;
    }
    return result;
}

std::string Isprim::expression(ParsentRef ref, std::string_view receiver) const {
    return std::visit([&]<class T>(const T& item) -> std::string {
        if constexpr (std::is_same_v<T, Name>) {
            if (auto kind = kind_reference(parsent, ref))
                return kind_constraint_spelling(*kind);
            return item.builtin ? "::" + item.text : item.text;
        } else if constexpr (std::is_same_v<T, KindKeyword>) {
            return kind_constraint_spelling(item.kind);
        } else if constexpr (std::is_same_v<T, LexicalPattern>) {
            return "patt$ " + join(item.items, " ", [&](const auto& part) {
                if (part.token)
                    return (part.highlight
                        ? "#[highlight(" + std::string(highlight_spelling(part.highlight->kind)) + ")] "
                        : std::string{}) + "$" +
                           part.token->spelling;
                return expression(*part.pattern);
            });
        } else if constexpr (std::is_same_v<T, LexicalToken>) {
            return "$" + item.token.spelling;
        } else if constexpr (std::is_same_v<T, LexicalInput>) {
            return "${" + spell_tokens(item.tokens, true) + "}";
        } else if constexpr (std::is_same_v<T, ExternalApplication>) {
            if (trace && !retain(Sugar::external_application))
                if (auto found = trace->external_calls.find(key(parsent[ref].span));
                    found != trace->external_calls.end() && found->second)
                    return application(found->second->callee, found->second->arguments, found->second->form);
            emitted_sugars.insert(Sugar::external_application);
            return operand(item.callee) + " " + spell_tokens(item.input);
        } else if constexpr (std::is_same_v<T, RedirectScope>) {
            return "@_ " + operand(item.operand);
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
        } else if constexpr (std::is_same_v<T, StringLiteral> ||
                             std::is_same_v<T, CharacterLiteral>) {
            return item.spelling;
        } else if constexpr (std::is_same_v<T, Mod>) {
            if (item.string_path)
                return "mod \"" + *item.string_path + "\"";
            return "mod " + join(item.path, "::", [](const Name& name) { return name.text; });
        } else if constexpr (std::is_same_v<T, Let>) {
            if (!item.type && item.initial) {
                auto initializer = *item.initial;
                while (const auto* group = std::get_if<Group>(&parsent[initializer].as)) {
                    if (!group->inner)
                        break;
                    initializer = *group->inner;
                }
                const auto prefix = item.mut ? "let mut=" : "let=";
                if (std::holds_alternative<PattApplication>(parsent[initializer].as))
                    return std::string(prefix) + "(" + expression(initializer) + ")";
                if (std::holds_alternative<Space>(parsent[initializer].as))
                    return std::string(prefix) + expression(initializer);
            }
            bool writable = item.mut;
            if (auto resolved = resolved_compent(ref); ctx && resolved)
                if (auto region = ctx->region_of(*resolved))
                    writable |= region->access == RegionAccess::inherited;
            std::string result = writable ? "let mut:" : "let:";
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
        } else if constexpr (std::is_same_v<T, BarList>) {
            return sum_list(expression_list(item.operands, ", "));
        } else if constexpr (std::is_same_v<T, Assignment>) {
            return expression(item.lhs) + " " + item.compound + "= " + expression(item.rhs);
        } else if constexpr (std::is_same_v<T, Dot>) {
            return dot(ref, item);
        } else if constexpr (std::is_same_v<T, ArrayInit>) {
            return "[" + join(item.elements, ", ", [&](const auto& entry) {
                auto value = expression(entry.value);
                if (!entry.key)
                    return value;
                const auto separator = entry.colon && retain(Sugar::array_initializer_colon)
                    ? ": " : " => ";
                return expression(*entry.key) + separator + value;
            }) + "]";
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
            return list(item.parts, item.pack);
        } else if constexpr (std::is_same_v<T, Type>) {
            if (const auto* stub = std::get_if<Stub>(&parsent[item.type].as))
                return (stub->implementation ? "#[intrinsic(" + stub->implementation->text + ")] " : "") +
                    std::string("type ...");
            return "type " + operand(item.type);
        } else if constexpr (std::is_same_v<T, Stub>) {
            return "...";
        } else if constexpr (std::is_same_v<T, Pointer>) {
            return item.writable ? "mut (" + expression(item.operand) + ")*"
                                 : operand(item.operand) + "*";
        } else if constexpr (std::is_same_v<T, MutableTarget>) {
            return "mut " + operand(item.operand);
        } else if constexpr (std::is_same_v<T, Indirect>) {
            const auto prefix = !item.address ? "*(" : item.writable ? "&mut (" : "&(";
            return prefix + expression(item.operand) + ")";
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
            if (std::holds_alternative<Name>(value) || std::holds_alternative<Path>(value) ||
                std::holds_alternative<Group>(value) ||
                (!item.resolve && std::holds_alternative<Retain>(value)))
                return prefix + expression(item.operand);
            return prefix + ("(" + expression(item.operand) + ")");
        } else if constexpr (std::is_same_v<T, Solve>) {
            return operand(item.operand) + "!";
        } else if constexpr (std::is_same_v<T, ConstExpr>) {
            auto operand = item.operand;
            while (const auto* group = std::get_if<Group>(&parsent[operand].as)) {
                if (!group->inner)
                    break;
                operand = *group->inner;
            }
            const auto previous = in_const_loop;
            in_const_loop |= std::holds_alternative<While>(parsent[operand].as);
            auto result = "const (" + expression(item.operand) + ")";
            in_const_loop = previous;
            return result;
        } else if constexpr (std::is_same_v<T, Scope>) {
            if (item.demand_regions)
                if (auto lowered = scoped_regions(item, parsent[ref].span); !lowered.empty())
                    return lowered;
            const bool resolved_comptime = deferred_comptime_scopes.contains(ref) ||
                (trace && trace->scoped_compents.contains(key(parsent[ref].span)));
            const bool comptime = item.in_bindings && (item.comptime_bindings || const_arms || resolved_comptime);
            auto previous = std::exchange(const_arms, comptime);
            auto output = block(item, false, comptime && resolved_comptime && !item.comptime_bindings
                ? Tail::compent : Tail::normal);
            const_arms = previous;
            return comptime ? "const " + output : output;
        } else if constexpr (std::is_same_v<T, Space>) {
            return "space " + block(item.body);
        } else if constexpr (std::is_same_v<T, ConstScope>) {
            auto previous = std::exchange(const_arms, true);
            auto output = block(item.body, false, Tail::construction);
            const_arms = previous;
            return "const " + output;
        } else if constexpr (std::is_same_v<T, Struct>) {
            return "struct " + block(item.body);
        } else if constexpr (std::is_same_v<T, Union>) {
            return "union " + block(item.body);
        } else if constexpr (std::is_same_v<T, Enum>) {
            return "enum " + block(item.body);
        } else if constexpr (std::is_same_v<T, BracedInit>) {
            auto output = operand(item.type);
            const auto owner = type_path(parsent[item.type].span);
            if (output == "_") {
                auto inferred = owner;
                if (inferred.empty() && receiver != "_")
                    inferred = receiver;
                if (!inferred.empty() && !retain(Sugar::constructor_type_omission))
                    output = inferred;
            }
            std::optional<std::string> initializers;
            if (!item.arguments.empty() && trace) {
                if (auto plan = trace->positional_structs.find(item.type);
                    plan != trace->positional_structs.end()) {
                    if (plan->second && !retain(Sugar::positional_initializer))
                        initializers = positional_initializers(*plan->second, owner, item.arguments);
                    if (!initializers)
                        emitted_sugars.insert(Sugar::positional_initializer);
                } else if (!resolved_compent(ref)) {
                    emitted_sugars.insert(Sugar::positional_initializer);
                }
            }
            if (!item.body) {
                if (initializers)
                    return output + block(Scope{.introduces_done = false}, false, Tail::normal, *initializers);
                return output + "{" + expression_list(item.arguments, ", ") + "}";
            }
            auto syntax = *item.body;
            if (item.fn_tail &&
                (!trace || !trace->expansions.contains(*item.fn_tail))) {
                syntax.tail = item.fn_tail;
                syntax.statements.pop_back();
            }
            auto body = block(syntax, false, Tail::normal, initializers ? *initializers : std::string_view{});
            if (!item.arguments.empty() && !initializers) {
                const auto arguments = expression_list(item.arguments, ", ");
                body.insert(1, arguments + ",");
            }
            return output + body;
        } else if constexpr (std::is_same_v<T, Fn>) {
            auto parameters = join(item.parameters, ", ", [&](const auto& parameter) {
                if (parameter.tail == ParameterTail::rest)
                    return std::string("...");
                return (parameter.name ? parameter.name->text + (parameter.external ? "!: " : ": ")
                                       : std::string{}) +
                    expression(parameter.type) +
                    (parameter.tail == ParameterTail::repeat ? " ..." : "") +
                    (parameter.initial ? " = " + expression(*parameter.initial) : "");
            });
            if (item.operator_pattern)
                parameters = "patt" + expression(*item.operator_pattern);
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
                if (const auto* stub = std::get_if<Stub>(&parsent[*item.body].as))
                    return (stub->implementation ? "#[intrinsic(" + stub->implementation->text + ")] " : "") +
                        output + " { ... }";
                const auto* scope = std::get_if<Scope>(&parsent[*item.body].as);
                if (scope && scope->introduces_done && !scope->label)
                    output += " " + block(*scope);
                else if (sugars.contains(Sugar::fn_expression_body) &&
                         !contains_exit(parsent[*item.body].span) && retain(Sugar::fn_expression_body))
                    output += " => " + expression(*item.body);
                else
                    output += " " + block(expression_bodies.at(ref));
            }
            return output;
        } else if constexpr (std::is_same_v<T, Form>) {
            auto parameters = join(item.parameters, ", ", [&](const auto& parameter) {
                if (parameter.tail == ParameterTail::rest)
                    return std::string("...");
                auto term = constraint_spelling(parameter.constraint);
                return parameter.name.text + (parameter.external ? "!" : parameter.inferred ? "?" : "") +
                    constraint_suffix(term) + (parameter.tail == ParameterTail::repeat ? " ..." : "") +
                    (parameter.initial ? " = " + expression(*parameter.initial) : "");
            });
            auto output = std::string(item.expanding ? "form!<" : "form<") + parameters + ">";
            auto term = item.result ? constraint_spelling(*item.result) : std::string{};
            if (item.result && term.find('{') != std::string::npos &&
                !std::holds_alternative<Group>(parsent[*item.result].as))
                term = "(" + term + ")";
            if (term.empty()) {
                term = form_result(ref);
                if (!term.empty() && retain(Sugar::form_result_omission))
                    term.clear();
            }
            if (term.starts_with("patt ") && term != "patt <>")
                term = "(" + term + ")";
            if (!term.empty())
                output += constraint_suffix(term);
            if (auto value = std::get_if<ParsentRef>(&item.body)) {
                if (sugars.contains(Sugar::form_expression_body) &&
                    !contains_exit(parsent[*value].span) && retain(Sugar::form_expression_body))
                    return output + " => " + expression(*value);
                return output + " " + block(expression_bodies.at(ref), false, Tail::construction);
            }
            const auto& body = std::get<Scope>(item.body);
            return output + " " + block(body, false, body.introduces_done ? Tail::construction : Tail::normal);
        } else if constexpr (std::is_same_v<T, FnFromProto>) {
            auto prototype = operand(item.prototype);
            if (sugars.contains(Sugar::fn_expression_body) &&
                !contains_exit(parsent[item.body].span) && retain(Sugar::fn_expression_body))
                return prototype + " => " + expression(item.body);
            auto body = block(expression_bodies.at(ref), false, Tail::grouped);
            if (!body.starts_with("{"))
                body = "{\n" + indent("(" + body + ")") + "\n}";
            return prototype + " " + body;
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
            if (trace && !item.inserted)
                if (auto inferred = trace->implicit_form_arguments.find(key(parsent[ref].span));
                    inferred != trace->implicit_form_arguments.end() && inferred->second) {
                    auto call = application(item.callee, item.arguments, false);
                    auto callee = expression(item.callee);
                    if (call.starts_with(callee + "(")) {
                        std::string arguments;
                        for (std::size_t i = 0; i < *inferred->second; ++i)
                            arguments += i ? ", _" : "_";
                        call.insert(callee.size(), "<" + arguments + ">");
                        return call;
                    }
                }
            if (trace && item.inserted)
                if (auto routed = trace->routed_arguments.find(key(parsent[ref].span));
                    routed != trace->routed_arguments.end())
                    return application(item.callee, routed->second, false);
            if (item.inserted)
                return expression(*item.inserted) + "->" + application(item.callee, item.arguments, false);
            return application(item.callee, item.arguments, false);
        } else if constexpr (std::is_same_v<T, FormApplication>) {
            if (trace && item.inserted)
                if (auto routed = trace->routed_arguments.find(key(parsent[ref].span));
                    routed != trace->routed_arguments.end())
                    return application(item.callee, routed->second, true, item.explicit_expansion);
            if (item.inserted)
                return expression(*item.inserted) + "^" + application(item.callee, item.arguments, true, item.explicit_expansion);
            return application(item.callee, item.arguments, true, item.explicit_expansion);
        } else if constexpr (std::is_same_v<T, Conditional>) {
            auto condition = expression(item.condition);
            auto unbraced = [&](auto ref) {
                const auto& scope = std::get<Scope>(parsent[ref].as);
                return !scope.introduces_done && scope.statements.empty() && scope.tail;
            };
            const bool open = (unbraced(item.consequent) ||
                (item.alternative && unbraced(*item.alternative))) && retain(Sugar::unbraced_if_arm);
            auto arm = [&](auto value) {
                const auto& scope = std::get<Scope>(parsent[value].as);
                return open && unbraced(value) ? expression(*scope.tail) : block(scope, true);
            };
            auto output = open || item.group_condition || condition.starts_with("(")
                ? "if (" + condition + ")" : "if " + condition;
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
            const auto control = item.comptime_limit
                ? "#[comptime_loop_limit(" + std::to_string(item.comptime_limit->count) + ")] " : "";
            if (!item.condition)
                return control + "loop" + label + " " + body;
            auto condition = expression(*item.condition);
            auto output = item.block_arms ? "while" + label + " " + condition :
                "while" + label + "(" + condition + ")";
            output = control + output + " " + body;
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
            if (item.label)
                output += ":" + expression(*item.label);
            if (item.value)
                output += " " + expression(*item.value);
            return output;
        } else if constexpr (std::is_same_v<T, Match>) {
            auto arms = join(item.arms, ",\n", [&](const auto& arm) {
                auto pattern = expression(arm.pattern);
                if (!retain(Sugar::match_pattern_omission))
                    pattern = (pattern.starts_with(':') ? "patt" : "patt ") + pattern;
                return indent(pattern + " => " + expression(arm.value));
            });
            auto label = item.label ? expression(*item.label) : std::string{};
            return "match" + label + " " + operand(item.subject) + " {\n" + arms + "\n}";
        } else if constexpr (std::is_same_v<T, PattExpression>) {
            auto term = expression(item.term);
            return (term.starts_with(':') ? "patt" : "patt ") + term;
        } else if constexpr (std::is_same_v<T, PattApplication>) {
            auto term = expression(item.pattern);
            return (term.starts_with(':') ? "patt" : "patt ") + term + " = " + expression(item.subject);
        } else if constexpr (std::is_same_v<T, PattTerm>) {
            using Syntax = PattSyntax;
            const auto description = [&](ParsentRef part) {
                auto text = expression(part);
                const auto* term = std::get_if<PattTerm>(&parsent[part].as);
                return term && (term->kind == Syntax::constraint || term->kind == Syntax::capture)
                    ? "(" + text + ")" : text;
            };
            const auto qualifier = [&](ParsentRef part) {
                auto text = expression(part);
                return text.starts_with("patt ") ? "(" + text + ")" : text;
            };
            switch (item.kind) {
                case Syntax::any: return "_";
                case Syntax::typed_value:
                    return ":" + expression(*item.operand) + ": " + expression(item.parts.front());
                case Syntax::place:
                    return (item.optional_access ? "mut? " : item.writable ? "mut " : "") + description(item.parts.front()) + " = ...";
                case Syntax::span: {
                    auto result = expression(item.parts[0]) +
                        (item.operation == "..=" ? "..=" : "..") + expression(item.parts[1]);
                    if (item.parts.size() == 3)
                        result += ".." + expression(item.parts[2]);
                    return result;
                }
                case Syntax::category:
                    return std::string(kind_keyword(std::get<KindKeyword>(parsent[*item.operand].as).kind));
                case Syntax::pattern_structure:
                    return "patt " + description(item.parts[0]) + " as " +
                        (item.capture_exported ? "" : "!pub ") +
                        (item.operation.empty() ? "_" : item.operation) +
                        (item.parts.size() == 2 ? ": " + description(item.parts[1]) : "");
                case Syntax::exact: {
                    const auto& form = parsent[*item.operand].as;
                    if (const auto* keyword = std::get_if<KindKeyword>(&form))
                        return std::string(kind_keyword(keyword->kind));
                    auto operand = expression(*item.operand);
                    // Lowered enum and union bodies can start with a use binding.
                    if (std::holds_alternative<Enum>(form) || std::holds_alternative<Union>(form))
                        return "@" + operand;
                    return operand;
                }
                case Syntax::constraint: {
                    return description(item.parts.front()) + " as _: " + qualifier(*item.operand);
                }
                case Syntax::capture: {
                    auto subject = item.parts.front();
                    std::optional<ParsentRef> constraint;
                    if (const auto* term = std::get_if<PattTerm>(&parsent[subject].as);
                        term && term->kind == Syntax::constraint) {
                        constraint = term->operand;
                        subject = term->parts.front();
                    }
                    const auto* term = std::get_if<PattTerm>(&parsent[subject].as);
                    const bool short_form = term && term->kind == Syntax::any &&
                        retain(Sugar::pattern_capture_omission);
                    auto out = short_form ? std::string{"as"} : description(subject) + " as";
                    if (!short_form || item.name->text != "_")
                        out += std::string(item.capture_exported ? " " : " !pub ") + item.name->text;
                    if (constraint)
                        out += ": " + qualifier(*constraint);
                    else if (!short_form || item.name->text == "_")
                        out += ": _";
                    return out;
                }
                case Syntax::variant: return expression(*item.operand) + "(" +
                                             expression_list(item.parts, ", ") + ")";
                case Syntax::name_binding:
                    return "use " + expression(item.parts[0]) + " = " + expression(item.parts[1]);
                case Syntax::nominal:
                    return "type " + expression(item.parts.front());
                case Syntax::either:
                case Syntax::sum: {
                    if (item.kind == Syntax::sum && item.unordered && item.parts.empty())
                        return "|...|";
                    auto items = join(item.parts, ", ", [&](auto part) {
                        auto text = expression(part);
                        const auto* pattern = std::get_if<PattTerm>(&parsent[part].as);
                        return pattern && pattern->kind == Syntax::either ? "(" + text + ")" : text;
                    });
                    if (item.unordered)
                        items += items.empty() ? "..?" : ", ..?";
                    if (items.empty())
                        return "sum ()";
                    auto text = sum_list(std::move(items));
                    return item.kind == Syntax::sum && !item.unordered ? text + " as _: type" : text;
                }
                case Syntax::signature: {
                    const auto kind = item.signature_kind;
                    const auto form = kind == Kind::form;
                    std::string out = form ? "form<" : "fn(";
                    for (std::size_t i = 0; i < item.fields.size(); ++i) {
                        if (i)
                            out += ", ";
                        if (item.tuple_selectors[i].pattern)
                            out += "(" + expression(*item.tuple_selectors[i].pattern) + "): ";
                        else if (!item.fields[i].text.empty())
                            out += item.fields[i].text + ": ";
                        out += expression(item.parts[i]);
                        if (std::ranges::binary_search(item.repeats, i))
                            out += " ...";
                    }
                    if (!item.gaps.empty())
                        out += item.fields.empty() ? "..." : ", ...";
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
                case Syntax::scope:
                case Syntax::constscope: {
                    const auto prefix = item.kind == Syntax::constscope ? "const { " : "{ ";
                    if (item.parts.empty())
                        return std::string(prefix) + "... }";
                    std::string result(prefix);
                    for (std::size_t i = 0; i <= item.parts.size(); ++i) {
                        if (std::ranges::binary_search(item.gaps, i))
                            result += i == item.parts.size() ? "... " : "...; ";
                        if (i == item.parts.size())
                            break;
                        result += expression(item.parts[i]);
                        result += item.operation == "tail" && i + 1 == item.parts.size() ? " " : "; ";
                    }
                    return result + "}";
                }
                case Syntax::literal: return "const _";
                case Syntax::pattern: return "patt _";
                case Syntax::region: {
                    std::string result = item.optional_access ? "let mut?" : item.writable ? "let mut" : "let";
                    if (!item.parts.empty())
                        result += ": " + expression(item.parts.front());
                    if (item.parts.size() == 2)
                        result += item.optional_initial ? " (= " + expression(item.parts.back()) + ")?" :
                            " = " + expression(item.parts.back());
                    return result;
                }
                case Syntax::structure:
                case Syntax::bindings:
                case Syntax::construction:
                case Syntax::pack:
                case Syntax::tuple:
                case Syntax::array: {
                    const bool bindings = item.kind == Syntax::bindings;
                    const bool construction = item.kind == Syntax::construction;
                    const bool pack = item.kind == Syntax::pack;
                    const bool tuple = pack || item.kind == Syntax::tuple;
                    const bool array = item.kind == Syntax::array;
                    const auto separator = bindings || construction ? "; " : ", ";
                    std::vector<std::string> entries;
                    for (std::size_t i = 0; i <= item.parts.size(); ++i) {
                        if (std::ranges::binary_search(item.gaps, i))
                            entries.push_back(item.rest_capture ? "... as " + item.rest_capture->text : "...");
                        if (i == item.parts.size())
                            break;
                        auto part = expression(item.parts[i]);
                        if (construction && item.operand) {
                            part = "_." + expression(item.initialization_targets[i]) + " = " + part;
                        } else if (bindings) {
                            auto selector = item.tuple_selectors[i].pattern;
                            auto name = selector ? expression(*selector) : item.fields[i].text;
                            if (!name.empty()) {
                                auto constraint = item.binding_constraints[i];
                                const auto prefix = item.binding_kind == Kind::space ? "pub use " : "use ";
                                part = prefix + name + (constraint ? ": " + expression(*constraint) : "") +
                                       " = " + part;
                            }
                        } else if (!item.fields.empty() && !item.fields[i].text.empty()) {
                            part = item.fields[i].text + ": " + part;
                        }
                        if (!bindings && !item.tuple_selectors.empty()) {
                            const auto& selector = item.tuple_selectors[i];
                            if (selector.name)
                                part = selector.name->text + ": " + part;
                            else if (selector.pattern)
                                part = expression(*selector.pattern) + ": " + part;
                        }
                        if (std::ranges::binary_search(item.repeats, i))
                            part += " ...";
                        entries.push_back(std::move(part));
                    }
                    if (item.unordered)
                        entries.emplace_back("..?");
                    auto text = join(entries, separator, [](const auto& part) { return part; });
                    if (bindings && !entries.empty() && entries.back() != "..." && entries.back() != "..?")
                        text += ";";
                    if (construction && !entries.empty() && entries.back() != "...")
                        text += ";";
                    if (pack)
                        return (text.starts_with("<") ? "< " : "<") + text + ">";
                    if (tuple && item.parts.size() == 1 && entries.size() == 1)
                        text += ",";
                    if (tuple)
                        return "(" + text + ")";
                    if (array)
                        return "[" + text + "]";
                    auto head = bindings ? std::string(kind_keyword(*item.binding_kind)) :
                                item.operand ? expression(*item.operand) : construction ? "_" : "struct";
                    return head + (text.empty() ? " {}" : " { " + text + " }");
                }
                case Syntax::array_type:
                case Syntax::slice_type:
                case Syntax::pointer_type: {
                    const auto part = item.parts.front();
                    auto base = expression(part);
                    const auto* term = std::get_if<PattTerm>(&parsent[part].as);
                    if (term && term->kind != Syntax::any && term->kind != Syntax::exact)
                        base = "(" + base + ")";
                    if (item.kind == Syntax::pointer_type)
                        return item.writable ? "mut (" + base + ")*" : base + "*";
                    return base + "[" + (item.kind == Syntax::array_type ? expression(item.parts[1]) : "") + "]";
                }
                case Syntax::expr: {
                    if (item.parts.empty())
                        return ": _";
                    auto inner = item.parts.front();
                    const auto* pattern = std::get_if<PattTerm>(&parsent[inner].as);
                    if (pattern && pattern->kind == Syntax::tuple)
                        return ": " + expression(inner);
                    return ": (" + expression(inner) + ")";
                }
                case Syntax::expr_operation: {
                    auto grouped = [&](ParsentRef part) {
                        auto text = expression(part);
                        return std::holds_alternative<Group>(parsent[part].as) ? text : "(" + text + ")";
                    };
                    if (item.operation == "arguments") {
                        std::vector<std::string> arguments;
                        for (std::size_t i = 0; i <= item.parts.size(); ++i) {
                            if (std::ranges::binary_search(item.gaps, i))
                                arguments.push_back(item.rest_capture ? "... as " + item.rest_capture->text : "...");
                            if (i < item.parts.size()) {
                                auto argument = expression(item.parts[i]);
                                if (std::ranges::binary_search(item.repeats, i))
                                    argument += " ...";
                                arguments.push_back(std::move(argument));
                            }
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
            std::string text = "concept {\n";
            auto setup = item.setup.begin();
            for (std::size_t i = 0; i <= item.requirements.size(); ++i) {
                for (; setup != item.setup.end() && setup->before == i; ++setup) {
                    const auto& block = std::get<Scope>(parsent[setup->scope].as);
                    for (const auto& line : block.statements)
                        text += indent(statement(line)) + "\n";
                }
                if (i != item.requirements.size()) {
                    const auto& requirement = item.requirements[i];
                    text += indent(expression(requirement.subject) +
                        (requirement.exact ? " <=> " : " => ") + expression(requirement.constraint)) + ",\n";
                }
            }
            return text + "}";
        }
    }, parsent[ref].as);
}

std::string Isprim::render_file() const {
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
            body += "#[export(" + control->abi.text + ")] ";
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
    return body;
}

std::string Isprim::file(bool module) const {
    emitted_sugars.clear();
    auto output = render_file();
    std::string header = module ? "#isprim(space" : "#isprim(scope";
    if (parsent.root.label)
        header += ", " + expression(*parsent.root.label);
    header += ")\n";
    if (!emitted_sugars.empty())
        header += "#sugar([" + join(emitted_sugars, ", ", sugar_name) + "])\n";
    return header + output;
}
} // namespace islang::parser
