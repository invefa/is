#include "semantics.hpp"
#include "compiler/isprim/isprim.hpp"
#include "json.hpp"
#include "product.hpp"
#include "source.hpp"
#include "compiler/source/sources.hpp"
#include <algorithm>
#include <set>
#include <sstream>
#include <tuple>
#include <type_traits>

namespace islang::analysis {
namespace {
std::string_view role_name(OccurrenceRole role) {
    switch (role) {
        case OccurrenceRole::binding:    return "binding";
        case OccurrenceRole::parameter:  return "parameter";
        case OccurrenceRole::member:     return "member";
        case OccurrenceRole::reference:  return "reference";
        case OccurrenceRole::expression: return "expression";
        case OccurrenceRole::definition: return "definition";
    }
    return "";
}

std::size_t number(CompentRef ref) {
    return static_cast<std::size_t>(ref);
}

template<class T>
std::string value_spelling(const T& value) {
    std::ostringstream out;
    std::visit([&](const auto& item) {
        using V = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<V, std::monostate>)
            out << "()";
        else if constexpr (std::is_same_v<V, std::string>)
            write_string(out, item);
        else if constexpr (std::is_same_v<V, Number>) {
            out << number_text(item);
            if (item.type != ValueType::i32)
                out << number_name(item.type);
        }
        else
            out << std::boolalpha << item;
    }, value);
    return out.str();
}

std::string entity_label(std::string_view kind, CompentRef id) {
    return std::string(kind) + " #" + std::to_string(number(id));
}

void write_links(std::ostream& out, const Bindings& links) {
    write_array(out, links, [&](const auto& link) {
        out << "{\"name\":";
        write_string(out, link.name);
        out << ",\"target\":" << number(link.target) << '}';
    });
}

struct CompentDescription {
    std::string_view kind;
    std::string      detail;
    Bindings         links;
};

struct RegionReference {
    std::string_view spelling;
    Span declaration;
};

class CompentDescriptions {
    const Compctx& ctx;
    const Sources& sources;
    const Occurrences& occurrences;
    const DefinitionBodies& bodies;
    SourceLocations& locations;
    std::vector<std::optional<Span>> definitions;
    std::vector<std::optional<Span>> expressions;
    std::vector<bool> named;
    std::set<std::pair<std::size_t, std::size_t>> name_spans;
    std::vector<std::string_view>   type_names;
    std::map<CompentRef, std::string_view> callable_names;
    std::vector<std::optional<CompentRef>> owners;

    std::string_view source_text(Span span) const {
        const auto& file = sources.containing(span);
        return std::string_view(file.text).substr(span.begin - file.origin, span.end - span.begin);
    }

    void write_expression_preview(std::ostream& out, CompentRef id, const Expr& expression) const {
        if (!named[number(id)] && !std::holds_alternative<AssignmentExpr>(expression.as))
            return;
        auto source = expressions[number(id)];
        const Declare* local = nullptr;
        if (auto scoped = std::get_if<AssignmentExpr>(&expression.as)) {
            // The assignment owns its storage only when elab emits a declaration in its program.
            if (scoped->program.statements.size() != 1 || !scoped->program.tail)
                return;
            local = std::get_if<Declare>(&scoped->program.statements.front());
            if (!local)
                return;
            source = scoped->program.tail->span;
        } else if (auto assignment = std::get_if<Assign>(&expression.as)) {
            source = Span{assignment->target.span.begin, assignment->source.span.end};
        }
        if (!source || source->end - source->begin > 768)
            return;

        std::vector<std::string_view> local_names;
        std::vector<RegionReference> references;
        auto gather = [&](Span extent, bool body) {
            auto start = std::lower_bound(occurrences.begin(), occurrences.end(), extent.begin,
                [](const Occurrence& item, std::size_t begin) { return item.range.begin < begin; });
            for (auto item = start; item != occurrences.end() && item->range.begin < extent.end; ++item) {
                if (item->range.end > extent.end || item->range.begin == item->range.end)
                    continue;
                if (item->role == OccurrenceRole::expression && item->compent != id) {
                    const auto* nested = std::get_if<Expr>(&ctx[item->compent]);
                    if (nested && std::holds_alternative<AssignmentExpr>(nested->as))
                        return false;
                }
                if (item->role != OccurrenceRole::reference || !item->declaration ||
                    !std::holds_alternative<Region>(ctx[item->compent]))
                    continue;

                auto spelling = source_text(item->range);
                auto declaration = *item->declaration;
                if (declaration.begin >= extent.begin && declaration.end <= extent.end)
                    continue;
                if (local && local->region.id == item->compent) {
                    if (!body || !name_spans.contains({item->range.begin, item->range.end}))
                        return false;
                    if (std::find(local_names.begin(), local_names.end(), spelling) == local_names.end())
                        local_names.push_back(spelling);
                } else if (std::none_of(references.begin(), references.end(), [&](const auto& ref) {
                    return ref.spelling == spelling && ref.declaration.begin == declaration.begin &&
                           ref.declaration.end == declaration.end;
                })) {
                    references.push_back({spelling, declaration});
                }
            }
            return true;
        };
        if (!gather(*source, true))
            return;

        if (local && local_names.empty()) {
            auto declaration = definitions[number(local->region.id)];
            if (!declaration || source->begin > declaration->begin || declaration->end > source->end)
                return;
            // The region is already declared by an operand in the source preview.
            local = nullptr;
        }
        if (std::any_of(references.begin(), references.end(), [&](const auto& ref) {
            return std::find(local_names.begin(), local_names.end(), ref.spelling) != local_names.end();
        }))
            return;
        if (local && local->initial &&
            (local->initial->span.end - local->initial->span.begin > 768 ||
             !gather(local->initial->span, false)))
            return;
        out << ",\"expressionPreview\":{\"text\":";
        write_string(out, source_text(*source));
        if (!local_names.empty()) {
            out << ",\"local\":{\"target\":" << number(local->region.id) << ",\"names\":";
            write_array(out, local_names, [&](auto name) { write_string(out, name); });
            out << ",\"mutable\":" << (ctx.writable(local->region.id) ? "true" : "false");
            if (local->initial) {
                out << ",\"initial\":";
                write_string(out, source_text(local->initial->span));
            }
            out << '}';
        }
        out << ",\"references\":";
        write_array(out, references, [&](const auto& ref) {
            out << "{\"name\":";
            write_string(out, ref.spelling);
            out << ',';
            locations.write(out, ref.declaration);
            out << '}';
        });
        out << '}';
    }

    std::string type(CompentRef id, unsigned depth = 0, bool alias = true) const {
        return ctx.describe_type(id, alias ? std::span<const std::string_view>{type_names} :
                                            std::span<const std::string_view>{}, depth);
    }

    std::string callable_type(CompentRef ref, const std::vector<std::string>& names,
                              const std::vector<std::optional<CompentRef>>& defaults) const {
        const auto& signature = type_as<FnType>(ctx[ref]);
        std::string result = "fn(";
        for (std::size_t i = 0; i < signature.parameters.size(); ++i) {
            if (i)
                result += ", ";
            if (i < names.size() && !names[i].empty())
                result += names[i] + ": ";
            result += type(signature.parameters[i]);
            if (signature.repeated == i)
                result += " ...";
            if (i < defaults.size() && defaults[i]) {
                if (const auto* literal = std::get_if<Literal>(&ctx[*defaults[i]]))
                    result += " = " + value_spelling(literal->value);
                else
                    result += " = …";
            }
        }
        if (signature.tail == parser::ParameterTail::rest)
            result += signature.parameters.empty() ? "..." : ", ...";
        return result + "): " + type(signature.result);
    }

    static void append_positions(CompentDescription& compent, const std::vector<CompentRef>& refs,
                                 std::string_view label) {
        for (std::size_t i = 0; i < refs.size(); ++i)
            compent.links.emplace_back(std::string(label) + ' ' + std::to_string(i), refs[i]);
    }

    CompentDescription expression(const Expr& expr) const {
        CompentDescription result{"expr", type(expr.type), {{"type", expr.type}}};
        auto link = [&](std::string name, EntRef ref) {
            result.links.emplace_back(std::move(name), ref.id);
        };
        std::visit([&]<class T>(const T& op) {
            if constexpr (std::is_same_v<T, Read>) {
                result.links.emplace_back("region", op.region);
            } else if constexpr (std::is_same_v<T, Update>) {
                link("region", op.target);
                link("operand", op.operand);
            } else if constexpr (std::is_same_v<T, AssignmentExpr>) {
                result.detail = "assignment: " + type(expr.type);
            } else if constexpr (std::is_same_v<T, Assign>) {
                result.detail = "assignment: " + type(expr.type);
                link("region", op.target);
                link("operand", op.source);
            } else if constexpr (std::is_same_v<T, BinaryExpr> || std::is_same_v<T, Comparison>) {
                link("left", op.lhs);
                link("right", op.rhs);
            } else if constexpr (std::is_same_v<T, Conditional>) {
                link("condition", op.condition);
                link("then", op.consequent);
                link("else", op.alternative);
            } else if constexpr (std::is_same_v<T, Match>) {
                if (op.program.tail)
                    link("decision", *op.program.tail);
            } else if constexpr (std::is_same_v<T, EnumComponent>) {
                link("subject", op.subject);
            } else if constexpr (std::is_same_v<T, SliceRange>) {
                link("base", op.base);
                if (op.lower)
                    link("lower", *op.lower);
                if (op.upper)
                    link("upper", *op.upper);
            } else if constexpr (std::is_same_v<T, Length>) {
                link("operand", op.operand);
            } else if constexpr (std::is_same_v<T, Address>) {
                link("region", op.place);
            } else if constexpr (std::is_same_v<T, Assert>) {
                link("condition", op.condition);
            } else if constexpr (std::is_same_v<T, While>) {
                if (op.condition)
                    link("condition", *op.condition);
                link("body", op.body);
                link("else", op.alternative);
            } else if constexpr (std::is_same_v<T, Exit>) {
                link("result", op.value);
            } else if constexpr (std::is_same_v<T, FnCall>) {
                link("fn", op.callee);
                for (std::size_t i = 0; i < op.arguments.size(); ++i)
                    link("argument " + std::to_string(i), op.arguments[i]);
            }
        }, expr.as);
        return result;
    }

public:
    CompentDescriptions(const Compctx& ctx, const Sources& sources, const Occurrences& occurrences,
             const DefinitionBodies& bodies, SourceLocations& locations)
        : ctx(ctx), sources(sources), occurrences(occurrences), bodies(bodies), locations(locations),
          definitions(ctx.size()), expressions(ctx.size()), named(ctx.size()), type_names(ctx.size()),
          owners(ctx.size()) {
        for (const auto& node : sources.parsent().nodes)
            if (std::holds_alternative<parser::Name>(node.as))
                name_spans.emplace(node.span.begin, node.span.end);

        for (const auto& item : occurrences)
            if (item.role == OccurrenceRole::definition && item.range.begin < item.range.end &&
                !definitions[number(item.compent)])
                definitions[number(item.compent)] = item.range;

        for (const auto& item : occurrences) {
            if (item.role == OccurrenceRole::binding) {
                named[number(item.compent)] = true;
                if (item.range.begin < item.range.end &&
                    (std::holds_alternative<Fn>(ctx[item.compent]) || std::holds_alternative<Form>(ctx[item.compent])))
                    callable_names.try_emplace(item.compent, source_text(item.range));
            }
            if (item.role != OccurrenceRole::expression || item.range.begin >= item.range.end ||
                !std::holds_alternative<Expr>(ctx[item.compent]))
                continue;
            auto& origin = expressions[number(item.compent)];
            // Prefer the computation inside a wrapping constscope or grouping.
            if (!origin || (origin->begin <= item.range.begin && item.range.end <= origin->end))
                origin = item.range;
        }

        for (const auto& item : occurrences) {
            if (item.role != OccurrenceRole::binding || item.instantiated || !ctx.is_type(item.compent) ||
                !type_names[number(item.compent)].empty())
                continue;
            const auto& file = sources.containing(item.range);
            type_names[number(item.compent)] = std::string_view(file.text).substr(
                item.range.begin - file.origin, item.range.end - item.range.begin);
        }
        auto set_owner = [&](CompentRef owner, const std::vector<CompentRef>& regions) {
            for (auto region : regions)
                owners[number(region)] = owner;
        };
        for (std::size_t i = 0; i < ctx.size(); ++i) {
            auto id = CompentRef{i};
            if (auto structure = type_if<Struct>(&ctx[id])) {
                set_owner(id, structure->fields);
                set_owner(id, structure->static_regions);
            } else if (auto variant = type_if<Union>(&ctx[id])) {
                set_owner(id, variant->regions);
            }
        }
        for (const auto& item : occurrences)
            if (item.role == OccurrenceRole::expression && !definitions[number(item.compent)] &&
                item.range.begin < item.range.end &&
                (std::holds_alternative<Expr>(ctx[item.compent]) ||
                 std::holds_alternative<StructInit>(ctx[item.compent]) ||
                 std::holds_alternative<InstanceInit>(ctx[item.compent]) ||
                 std::holds_alternative<ArrayInit>(ctx[item.compent]) ||
                 std::holds_alternative<TupleInit>(ctx[item.compent]) ||
                 std::holds_alternative<EnumInit>(ctx[item.compent]) ||
                 std::holds_alternative<UnionInit>(ctx[item.compent]) ||
                 std::holds_alternative<Dereference>(ctx[item.compent]) ||
                 std::holds_alternative<ArrayIndex>(ctx[item.compent])))
                definitions[number(item.compent)] = item.range;
    }

    CompentDescription describe(CompentRef id) const {
        const auto& compent = ctx[id];
        if (has_type<BaseType>(compent))
            return {"basetype", type(id)};
        if (auto literal = std::get_if<Literal>(&compent)) {
            std::ostringstream value;
            std::visit([&](const auto& literal) {
                using T = std::decay_t<decltype(literal)>;
                if constexpr (std::is_same_v<T, std::string>)
                    write_string(value, literal);
                else if constexpr (std::is_same_v<T, Number>)
                    value << number_text(literal);
                else
                    value << std::boolalpha << literal;
            }, literal->value);
            return {"literal", type(*ctx.type_of_value(id)) + " = " + value.str()};
        }
        if (has_type<Unit>(compent))
            return {"unit", "()"};
        if (auto region = ctx.region_of(id)) {
            const auto* field = std::get_if<FieldPlace>(&compent);
            auto prefix = region->is_static ? "static " : "";
            auto access = field ? (ctx.writable(id) ? "mut " : "") :
                          region->access == RegionAccess::inherited ? "inherited " :
                          region->access == RegionAccess::writable ? "mut " : "";
            CompentDescription result{field ? "field position" : "region",
                          std::string(prefix) + access + type(region->type),
                          {{"type", region->type}}};
            if (field) {
                result.links.emplace_back("base", field->base);
                result.links.emplace_back("field", field->field);
            } else if (region->initial) {
                result.links.emplace_back("initializer", region->initial->id);
            }
            return result;
        }
        if (auto expr = std::get_if<Expr>(&compent))
            return expression(*expr);
        if (auto structure = type_if<Struct>(&compent)) {
            CompentDescription result{"struct", std::to_string(structure->fields.size()) + " fields",
                          structure->members};
            std::erase_if(result.links, [](const Binding& link) { return link.name.empty(); });
            for (std::size_t i = 0; i < structure->fields.size(); ++i) {
                auto field = structure->fields[i];
                if (std::none_of(result.links.begin(), result.links.end(),
                                 [field](const auto& link) { return link.target == field; }))
                    result.links.emplace_back("field " + std::to_string(i), field);
            }
            return result;
        }
        if (auto init = std::get_if<InstanceInit>(&compent))
            return {"initializer", type(init->type), {{"type", init->type}}};
        if (auto init = std::get_if<StructInit>(&compent)) {
            CompentDescription result{"struct initializer", type(init->type), {{"type", init->type}}};
            for (std::size_t i = 0; i < init->arguments.size(); ++i)
                result.links.emplace_back("argument " + std::to_string(i), init->arguments[i].id);
            return result;
        }
        if (auto init = std::get_if<ArrayInit>(&compent)) {
            CompentDescription result{"array initializer", type(init->type), {{"type", init->type}}};
            for (std::size_t i = 0; i < init->elements.size(); ++i)
                result.links.emplace_back("element " + std::to_string(i), init->elements[i].id);
            return result;
        }
        if (auto init = std::get_if<TupleInit>(&compent)) {
            CompentDescription result{"tuple initializer", type(init->type), {{"type", init->type}}};
            for (std::size_t i = 0; i < init->parts.size(); ++i)
                result.links.emplace_back("component " + std::to_string(i), init->parts[i].id);
            return result;
        }
        if (auto init = std::get_if<EnumInit>(&compent)) {
            auto owner = std::get<EnumVariant>(ctx[init->variant]).owner;
            auto kind = has_type<SumType>(ctx[owner]) ? "sum initializer" : "enum initializer";
            CompentDescription result{kind, type(owner), {{"type", owner}, {"variant", init->variant}}};
            if (init->payload)
                result.links.emplace_back("payload", init->payload->id);
            return result;
        }
        if (auto init = std::get_if<UnionInit>(&compent)) {
            CompentDescription result{"union initializer", type(init->type), {{"type", init->type}}};
            if (init->initial)
                result.links.emplace_back("initializer", init->initial->id);
            return result;
        }
        if (auto member = std::get_if<UnionMember>(&compent)) {
            auto value_type = *ctx.type_of_value(id);
            return {"field position", type(value_type),
                    {{"type", value_type}, {"base", member->base.id}, {"field", member->member}}};
        }
        if (auto dereference = std::get_if<Dereference>(&compent))
            return {"dereference", type(dereference->type),
                    {{"type", dereference->type}, {"pointer", dereference->pointer.id}}};
        if (auto index = std::get_if<ArrayIndex>(&compent)) {
            auto base = ctx.type_of_value(index->base.id);
            auto kind = base && has_type<Tuple>(ctx[*base]) ?
                            "field position" : "array index";
            return {kind, type(index->type),
                    {{"type", index->type}, {"base", index->base.id}, {"index", index->index.id}}};
        }
        if (auto choice = type_if<Union>(&compent))
            return {"union", std::to_string(choice->regions.size()) + " regions", choice->members};
        if (auto enumeration = type_if<Enum>(&compent))
            return {"enum", std::to_string(enumeration->variants.size()) + " variants",
                    enumeration->members};
        if (auto sum = type_if<SumType>(&compent)) {
            CompentDescription result{"sumtype", type(id, 0, false)};
            for (auto ref : sum->variants) {
                auto payload = std::get<EnumVariant>(ctx[ref]).payload;
                result.links.emplace_back("alternative " + type(payload), payload);
            }
            return result;
        }
        if (auto variant = std::get_if<EnumVariant>(&compent)) {
            CompentDescription result{"enum variant", type(variant->payload),
                                       {{"enum", variant->owner}, {"payload type", variant->payload}}};
            if (variant->region)
                result.links.emplace_back("region", *variant->region);
            return result;
        }
        if (auto scope = std::get_if<Scope>(&compent)) {
            if (scope->captured)
                return {"scope", {}};
            CompentDescription result{"scope", type(scope->body.result), {{"result type", scope->body.result}}};
            if (scope->body.tail)
                result.links.emplace_back("tail", scope->body.tail->id);
            return result;
        }
        if (auto name = std::get_if<Name>(&compent)) {
            CompentDescription result{"name", name->spelling};
            if (name->target)
                result.links.emplace_back("target", *name->target);
            return result;
        }
        if (auto scope = std::get_if<ConstScope>(&compent)) {
            CompentDescription result{"constscope", scope->result ? "constructed" : "retained"};
            if (scope->result)
                result.links.emplace_back("result", *scope->result);
            return result;
        }
        if (auto space = std::get_if<Space>(&compent))
            return {"space", std::to_string(space->exports.size()) + " exports", space->exports};
        if (auto reference = std::get_if<ParameterReference>(&compent))
            return {"parameter reference", reference->name};
        if (auto pack = std::get_if<Pack>(&compent)) {
            CompentDescription result{"pack", std::to_string(pack->parts.size()) + " components", pack->members};
            append_positions(result, pack->parts, "component");
            return result;
        }
        if (auto tuple = type_if<Tuple>(&compent)) {
            CompentDescription result{"tuple", type(id, 0, false), tuple->members};
            append_positions(result, tuple->parts, "component");
            return result;
        }
        if (auto array = type_if<Array>(&compent)) {
            CompentDescription result{"array", type(id, 0, false), {{"element", array->element}}};
            if (array->index_enum)
                result.links.emplace_back("index type", *array->index_enum);
            return result;
        }
        if (auto pointer = type_if<Pointer>(&compent))
            return {"pointer", type(id, 0, false), {{"target", pointer->target}}};
        if (auto slice = type_if<Slice>(&compent))
            return {"slice", type(id, 0, false), {{"element", slice->element}}};
        if (auto nominal = type_if<Nominal>(&compent))
            return {"type", "type " + type(nominal->underlying), {{"underlying", nominal->underlying}}};
        if (auto fn_type = type_if<FnType>(&compent)) {
            CompentDescription result{"fntype", type(id), {{"result", fn_type->result}}};
            append_positions(result, fn_type->parameters, "parameter");
            return result;
        }
        if (auto prototype = std::get_if<FnProto>(&compent))
            return {"fnproto", callable_type(prototype->signature, prototype->names, prototype->defaults),
                    {{"signature", prototype->signature}}};
        if (auto fn = std::get_if<Fn>(&compent)) {
            CompentDescription result{"fn", callable_type(fn->signature, fn->names, fn->defaults), {{"signature", fn->signature}}};
            append_positions(result, fn->parameters, "parameter");
            if (fn->body)
                result.links.emplace_back("body", fn->body->id);
            return result;
        }

        if (auto kind = constraint_kind(id, ctx))
            return {"kind", std::string(kind_spelling(*kind))};
        if (const auto* pattern = std::get_if<Patt>(&compent)) {
            CompentDescription result{"pattern", {}};
            std::set<std::string_view> captures;
            auto capture_names = [&](auto&& self, const Patt& part) -> void {
                if (part.capture)
                    captures.insert(part.capture->text);
                for (auto child : part.parts)
                    self(self, std::get<Patt>(ctx[child]));
                for (auto child : part.tuple_indices)
                    if (child)
                        self(self, std::get<Patt>(ctx[*child]));
            };
            capture_names(capture_names, *pattern);
            for (auto name : captures)
                result.detail += (result.detail.empty() ? "Captures " : ", ") + std::string(name);
            for (std::size_t i = 0; i < pattern->parts.size(); ++i) {
                auto name = i < pattern->fields.size() ? pattern->fields[i].name :
                    "part " + std::to_string(i);
                result.links.emplace_back(std::move(name), pattern->parts[i]);
            }
            if (pattern->operand)
                result.links.emplace_back("operand", *pattern->operand);
            return result;
        }
        if (std::holds_alternative<Concept>(compent))
            return {"concept", {}};
        if (const auto* token = std::get_if<LexicalToken>(&compent))
            return {"token", "$" + token->token.spelling};
        if (const auto* tokens = std::get_if<LexicalTokens>(&compent))
            return {"tokens", std::to_string(tokens->tokens->size()) + " lexical tokens"};
        if (const auto* symbol = std::get_if<Symbol>(&compent)) {
            CompentDescription result{"symbol", std::to_string(symbol->candidates.size()) + " overloads"};
            for (auto candidate : symbol->candidates)
                result.links.emplace_back("candidate", candidate.id);
            return result;
        }
        const auto& form = std::get<Form>(compent);
        const auto* body = std::get_if<FormBody>(&form.body);
        const auto* syntax = body ? std::get_if<parser::Form>(&(*body->source)[body->definition].as)
                                  : nullptr;
        auto constraint = [&](CompentRef ref, std::optional<parser::ParsentRef> written) {
            if (auto parameter = std::get_if<ParameterReference>(&ctx[ref]))
                return parameter->name;
            if (auto kind = constraint_kind(ref, ctx)) {
                if (auto keyword = kind_keyword(*kind); !keyword.empty())
                    return std::string(keyword);
                return "::Kinds::" + std::string(kind_member(*kind));
            }
            if (written && (std::holds_alternative<Patt>(ctx[ref]) ||
                            std::holds_alternative<Concept>(ctx[ref])))
                return std::string(source_text((*body->source)[*written].span));
            if (const auto* patt = std::get_if<Patt>(&ctx[ref]))
                return std::string(patt->lexical ? "patt$" : "patt");
            return type(ref);
        };
        std::string signature = syntax && syntax->expanding ? "form!<" : "form<";
        for (std::size_t i = 0; i < form.parameters.size(); ++i) {
            if (i != 0)
                signature += ", ";
            if (syntax) {
                signature += syntax->parameters[i].name.text;
                if (syntax->parameters[i].external)
                    signature += '!';
                if (syntax->parameters[i].inferred)
                    signature += '?';
                signature += ": ";
            }
            signature += constraint(form.parameters[i],
                syntax ? std::optional{syntax->parameters[i].constraint} : std::nullopt);
            if (form.repeated == i)
                signature += " ...";
            if (syntax && syntax->parameters[i].initial)
                signature += " = " + std::string(source_text((*body->source)[*syntax->parameters[i].initial].span));
        }
        if (form.tail == parser::ParameterTail::rest)
            signature += form.parameters.empty() ? "..." : ", ...";
        signature += ">";
        if (form.result) {
            signature += ": ";
            signature += constraint(*form.result, syntax ? syntax->result : std::nullopt);
        }
        return {"form", std::move(signature)};
    }

    void write_guarantees(std::ostream& out, const Form& form) const {
        const auto* body = std::get_if<FormBody>(&form.body);
        if (!body || form.parameters.size() != 1)
            return;
        const auto& syntax = *body->source;
        const auto& declaration = std::get<parser::Form>(syntax[body->definition].as);
        const auto* expression = std::get_if<parser::ParsentRef>(&declaration.body);
        if (!expression)
            return;
        auto ungroup = [&](parser::ParsentRef ref) -> const parser::AstNode& {
            while (const auto* group = std::get_if<parser::Group>(&syntax[ref].as)) {
                if (!group->inner)
                    break;
                ref = *group->inner;
            }
            return syntax[ref];
        };
        const auto* predicate = std::get_if<parser::Concept>(&ungroup(*expression).as);
        if (!predicate)
            return;
        out << ",\"guarantees\":[";
        bool first = true;
        for (const auto& requirement : predicate->requirements) {
            const auto* path = std::get_if<parser::Path>(&ungroup(requirement.subject).as);
            if (!path || path->names.empty())
                continue;
            const auto* base = std::get_if<parser::Name>(&syntax[path->base].as);
            if (!base || base->builtin || base->text != declaration.parameters.front().name.text)
                continue;
            if (!first)
                out << ',';
            first = false;
            const auto& expected = ungroup(requirement.constraint);
            const auto declared_kind = kind_reference(syntax, requirement.constraint);
            const auto* signature = std::get_if<parser::Fn>(&expected.as);
            const bool callable = (!requirement.exact && signature && !signature->body) ||
                                  declared_kind == Kind::fn;
            out << "{\"path\":";
            write_array(out, path->names, [&](const auto& part) { write_string(out, part.text); });
            out << ",\"constraint\":";
            write_string(out, source_text(syntax[requirement.constraint].span));
            out << ",\"exact\":" << (requirement.exact ? "true" : "false");
            out << ",\"kind\":";
            write_string(out, callable ? "fn" : "guaranteed member");
            out << ",\"declaration\":{";
            const auto member = path->names.back().span;
            locations.write(out, member);
            out << "}}";
        }
        out << ']';
    }

    void write(std::ostream& out, const SemanticTrace& trace, const std::vector<bool>& relevant) const {
        const auto& evaluations = trace.evaluations;
        const bool editor = !relevant.empty();
        out << '[';
        for (std::size_t i = 0; i < ctx.size(); ++i) {
            if (i != 0)
                out << ',';
            if (editor && !relevant[i]) {
                out << "null";
                continue;
            }
            auto description = describe(CompentRef{i});
            out << "{\"kind\":";
            write_string(out, description.kind);
            out << ",\"detail\":";
            write_string(out, description.detail);
            out << ",\"links\":";
            write_links(out, description.links);
            auto id = CompentRef{i};
            const auto& compent = ctx[id];
            if (auto name = callable_names.find(id); name != callable_names.end()) {
                out << ",\"bindingName\":";
                write_string(out, name->second);
            }
            if (auto expr = std::get_if<Expr>(&compent)) {
                if (!editor)
                    write_expression_preview(out, id, *expr);
                if (std::holds_alternative<Length>(expr->as))
                    out << ",\"projection\":\"length\"";
            }
            auto value_type = ctx.type_of_value(id);
            if (auto region = ctx.region_of(id))
                value_type = region->type;
            else if (auto initializer = std::get_if<StructInit>(&compent))
                value_type = initializer->type;
            if (value_type) {
                out << ",\"valueType\":";
                write_string(out, type(*value_type));
                out << ",\"valueTypeRef\":" << number(*value_type);
            }
            if (std::holds_alternative<Literal>(compent) || trace.materialized_values.contains(id))
                out << ",\"constexpr\":true";
            if (auto value = evaluations.find(id); !editor && value != evaluations.end() && value->second) {
                out << ",\"constant\":";
                write_string(out, value_spelling(*value->second));
            } else if (auto literal = std::get_if<Literal>(&compent); !editor && literal) {
                out << ",\"constant\":";
                write_string(out, value_spelling(literal->value));
            }
            auto owner = owners[i];
            if (auto place = std::get_if<FieldPlace>(&compent))
                owner = ctx.type_of_value(place->base);
            else if (auto member = std::get_if<UnionMember>(&compent))
                owner = ctx.type_of_value(member->base.id);
            else if (auto index = std::get_if<ArrayIndex>(&compent)) {
                auto base = ctx.type_of_value(index->base.id);
                if (base && has_type<Tuple>(ctx[*base]))
                    owner = base;
            } else if (auto variant = std::get_if<EnumVariant>(&compent))
                owner = variant->owner;
            if (owner && !editor) {
                out << ",\"ownerType\":";
                write_string(out, type(*owner));
            }
            if (auto form = std::get_if<Form>(&compent)) {
                if (const auto* body = std::get_if<FormBody>(&form->body);
                    body && std::get<parser::Form>((*body->source)[body->definition].as).expanding)
                    out << ",\"nonHygienic\":true";
                write_guarantees(out, *form);
                if (auto product = form_product(*form, ctx)) {
                    out << ",\"product\":";
                    write_product(out, *product);
                }
            }
            auto definition = definitions[i];
            if (!definition) {
                if (auto place = std::get_if<FieldPlace>(&compent))
                    definition = definitions[number(place->field)];
                else if (auto member = std::get_if<UnionMember>(&compent))
                    definition = definitions[number(member->member)];
            }
            if (definition && !editor) {
                out << ",\"definition\":";
                locations.write_definition(out, *definition, bodies);
            }
            out << '}';
        }
        out << ']';
    }
};
} // namespace

void write_semantics(std::ostream& out, const Module& module, SemanticTrace& trace,
                     const Sources& sources, bool editor) {
    SourceLocations locations(sources);
    auto& occurrences = trace.occurrences;
    occurrences.insert(occurrences.end(), trace.pattern_fields.begin(), trace.pattern_fields.end());
    auto key = [](const Occurrence& item) {
        return std::tuple(item.range.begin, item.range.end, item.role, item.compent,
                          item.declaration.has_value(),
                          item.declaration ? item.declaration->begin : 0,
                          item.declaration ? item.declaration->end : 0, item.instantiated, item.colorable);
    };
    std::sort(occurrences.begin(), occurrences.end(), [&](const auto& a, const auto& b) {
        return key(a) < key(b);
    });
    auto last = std::unique(occurrences.begin(), occurrences.end(), [&](const auto& a, const auto& b) {
        return key(a) == key(b);
    });
    occurrences.erase(last, occurrences.end());

    out << "{\"entryType\":" << number(module.entry.result) << ",\"bindings\":";
    write_links(out, module.bindings);
    out << ",\"occurrences\":";
    auto end = sources.entry().text.size();
    auto shapes = editor ? std::map<std::size_t, Span>{} : binding_sources(sources);
    auto bodies = editor ? DefinitionBodies{} : definition_bodies(sources);
    std::map<std::size_t, Span> used_shapes;
    out << '[';
    bool first = true;
    for (const auto& item : occurrences) {
        if (item.range.end > end)
            break;
        if (editor && (item.role == OccurrenceRole::expression || item.role == OccurrenceRole::definition))
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, item.range);
        out << ",\"role\":";
        write_string(out, role_name(item.role));
        out << ",\"target\":" << number(item.compent);
        if (item.declaration) {
            out << ",\"declaration\":{";
            locations.write(out, *item.declaration);
            out << '}';
        }
        if (item.instantiated)
            out << ",\"instantiated\":true";
        if (!item.colorable)
            out << ",\"colorable\":false";
        auto binding = item.declaration;
        if (!binding && (item.role == OccurrenceRole::parameter || item.role == OccurrenceRole::member ||
                         item.role == OccurrenceRole::binding))
            binding = item.range;
        if (binding) {
            if (auto shape = shapes.find(binding->begin); shape != shapes.end()) {
                out << ",\"bindingSource\":" << shape->first;
                used_shapes.insert(*shape);
            }
        }
        out << '}';
    }
    out << ']';
    out << ",\"overloadCalls\":[";
    first = true;
    for (const auto& [range, calls] : trace.overload_calls) {
        if (range.second > end)
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, {range.first, range.second});
        out << ",\"choices\":";
        write_array(out, calls, [&](const auto& call) {
            out << "{\"symbol\":" << number(call.symbol) << ",\"selected\":" << number(call.selected)
                << ",\"kind\":\"";
            const auto* fn = std::get_if<Fn>(&module.ctx[call.implementation.value_or(call.selected)]);
            out << (fn && fn->intrinsic ? "islangBuiltinOperator" : call.function ? "function" : "macro") << '"';
            if (call.implementation)
                out << ",\"implementation\":" << number(*call.implementation);
            out << '}';
        });
        out << '}';
    }
    out << ']';
    out << ",\"fnFormCalls\":[";
    first = true;
    for (const auto& [begin, finish] : trace.fn_form_calls) {
        if (finish > end)
            continue;
        if (!first)
            out << ',';
        first = false;
        write_span(out, {begin, finish});
    }
    out << "],\"probes\":[";
    first = true;
    for (const auto& [span, flags] : trace.probes) {
        if (span.second > end)
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, Span{span.first, span.second});
        out << ",\"flags\":" << flags << '}';
    }
    out << ']';
    out << ",\"contextualKeywords\":[";
    first = true;
    for (const auto& [range, highlight] : trace.contextual_highlights) {
        if (range.second > end || highlight != Highlight::keyword)
            continue;
        if (!first)
            out << ',';
        first = false;
        write_span(out, {range.first, range.second});
    }
    out << "],\"contextualHighlights\":[";
    first = true;
    for (const auto& [range, highlight] : trace.contextual_highlights) {
        if (range.second > end || !highlight)
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, {range.first, range.second});
        out << ",\"category\":";
        write_string(out, highlight_spelling(*highlight));
        out << '}';
    }
    out << "],\"redirectedBindings\":[";
    first = true;
    for (const auto& redirected : trace.redirected_bindings) {
        if (redirected.scope.end > end)
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, redirected.scope);
        out << ",\"names\":[";
        bool first_name = true;
        for (const auto& [name, target] : redirected.names) {
            if (!first_name)
                out << ',';
            first_name = false;
            out << "{\"name\":";
            write_string(out, name);
            out << ",\"target\":" << number(target) << '}';
        }
        out << "]}";
    }
    out << "],\"formApplications\":[";
    first = true;
    for (const auto& call : trace.form_calls) {
        if (call.range.end > end)
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, call.range);
        out << ",\"callee\":";
        write_span(out, call.callee);
        if (call.result)
            out << ",\"result\":" << number(*call.result);
        if (call.non_hygienic)
            out << ",\"nonHygienic\":true";
        if (call.transfers_control)
            out << ",\"transfersControl\":true";
        out << ",\"statements\":" << call.statements << ",\"published\":[";
        for (std::size_t i = 0; i < call.published.size(); ++i) {
            if (i != 0)
                out << ',';
            write_string(out, call.published[i]);
        }
        out << "]}";
    }
    out << "],\"bindingSources\":{";
    first = true;
    for (const auto& [key, span] : used_shapes) {
        if (!first)
            out << ',';
        first = false;
        out << '"' << key << "\":";
        locations.write_definition(out, span, bodies);
    }
    out << '}';
    out << ",\"entities\":";
    std::vector<bool> relevant;
    if (editor) {
        relevant.resize(module.ctx.size());
        std::vector<CompentRef> pending;
        const auto add = [&](CompentRef id) {
            if (!relevant[number(id)]) {
                relevant[number(id)] = true;
                pending.push_back(id);
            }
        };
        add(module.entry.result);
        for (const auto& binding : module.bindings)
            add(binding.target);
        for (const auto& item : occurrences)
            if (item.range.end <= end && item.role != OccurrenceRole::expression &&
                item.role != OccurrenceRole::definition)
                add(item.compent);
        for (const auto& redirected : trace.redirected_bindings)
            if (redirected.scope.end <= end)
                for (const auto& [name, target] : redirected.names)
                    add(target);
        for (const auto& call : trace.form_calls)
            if (call.range.end <= end && call.result)
                add(*call.result);
        for (const auto& [range, calls] : trace.overload_calls)
            if (range.second <= end)
                for (const auto& call : calls) {
                    add(call.symbol);
                    add(call.selected);
                    if (call.implementation)
                        add(*call.implementation);
                }
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const auto& value = module.ctx[pending[i]];
            if (auto space = std::get_if<Space>(&value))
                for (const auto& member : space->exports)
                    add(member.target);
            if (auto symbol = std::get_if<Symbol>(&value))
                for (auto candidate : symbol->candidates)
                    add(candidate.id);
            if (auto enumeration = type_if<Enum>(&value))
                for (const auto& member : enumeration->members)
                    add(member.target);
        }
    }
    CompentDescriptions(module.ctx, sources, occurrences, bodies, locations).write(out, trace, relevant);

    out << ",\"primitives\":[";
    if (editor) {
        out << "]}";
        return;
    }
    parser::Isprim isprim(*module.syntax, &module.ctx, &trace);
    const auto& text = sources.entry().text;
    first = true;
    for (std::size_t i = 0; i < sources.entry_node_count(); ++i) {
        const auto& node = sources.parsent().nodes[i];
        const auto span = node.span;
        if (span.end <= span.begin || span.end > text.size() || span.end - span.begin > 240)
            continue;
        const auto spelling = std::string_view(text).substr(span.begin, span.end - span.begin);
        const bool call = std::holds_alternative<parser::Call>(node.as) ||
                          std::holds_alternative<parser::FormApplication>(node.as);
        bool sugar = std::holds_alternative<parser::ExternalApplication>(node.as) ||
                     std::holds_alternative<parser::Dot>(node.as) ||
                     std::holds_alternative<parser::SpaceSelection>(node.as);
        if (call)
            sugar = node.operators.size() != 2 || spelling.find(';') != std::string_view::npos;
        if (std::holds_alternative<parser::Subscript>(node.as))
            sugar = spelling.ends_with("]") &&
                (spelling.find(';') != std::string_view::npos ||
                 std::holds_alternative<parser::Subscript>(
                     sources.parsent()[std::get<parser::Subscript>(node.as).base].as));
        if (!sugar)
            continue;
        auto primitive = isprim.expression(parser::ParsentRef{i});
        if (primitive == spelling || primitive.size() > 360)
            continue;
        if (!first)
            out << ',';
        first = false;
        out << "{\"range\":";
        write_span(out, span);
        out << ",\"text\":";
        write_string(out, primitive);
        out << '}';
    }
    out << "]}";
}
} // namespace islang::analysis
