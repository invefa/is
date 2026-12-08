#include "eval.hpp"
#include "compiler/isvm/representation.hpp"
#include "base/union_storage.hpp"
#include <algorithm>
#include <span>
#include <set>

namespace islang {
namespace {
struct ConstantUnion {
    CompentRef   type;
    UnionStorage storage;
};

struct ConstantElements;
using Constant = std::variant<std::monostate, Number, bool, std::string,
                              std::shared_ptr<const ConstantElements>, ConstantUnion>;

struct ConstantElements {
    CompentRef           type;
    std::vector<Constant> elements;
    std::optional<CompentRef> variant;
};

std::optional<std::size_t> checked_index(const Constant& value, std::size_t size) {
    auto number = std::get_if<Number>(&value);
    auto index = number ? integer_value(*number) : std::nullopt;
    if (!index || *index < 0 || static_cast<std::uint64_t>(*index) >= size)
        return {};
    return static_cast<std::size_t>(*index);
}

EvaluationResult<Constant> replace_element(const Constant& value, std::span<const EntRef> indices,
                                 std::span<const Constant> offsets, const Constant& replacement) {
    if (indices.empty())
        return replacement;
    auto array = std::get_if<std::shared_ptr<const ConstantElements>>(&value);
    auto index = array ? checked_index(offsets.front(), (*array)->elements.size()) : std::nullopt;
    if (!index)
        return Diag{DiagId::invalid_operation, indices.front().span, "array index out of bounds"};
    auto item = replace_element((*array)->elements[*index], indices.subspan(1), offsets.subspan(1),
                                replacement);
    if (!item)
        return item.error();
    auto updated = **array;
    updated.elements[*index] = std::move(item).value();
    return Constant{std::make_shared<const ConstantElements>(std::move(updated))};
}

void observe(Evaluations& trace, CompentRef compent, const std::optional<EvalValue>& value) {
    auto [entry, first] = trace.try_emplace(compent, value);
    if (!first && entry->second != value)
        entry->second.reset();
}

struct Outcome {
    Constant              value;
    std::optional<ExitId> target;
    ExitKind              kind{};
};

struct Frame {
    std::map<CompentRef, std::optional<Constant>> slots;
    Frame*                                        parent{};
    std::set<CompentRef>                           split_structs;

    bool split(CompentRef id) const {
        for (auto frame = this; frame; frame = frame->parent) {
            if (frame->slots.contains(id))
                return frame->split_structs.contains(id);
        }
        return false;
    }

    std::optional<Constant>* slot(CompentRef id) {
        for (auto frame = this; frame; frame = frame->parent) {
            auto it = frame->slots.find(id);
            if (it != frame->slots.end())
                return &it->second;
        }
        return nullptr;
    }
};

class Evaluator {
    const Compctx& ctx;
    Evaluations*   trace;
    std::size_t    remaining_steps = 100'000;

    static Diag error(Span span, std::string message) {
        return {DiagId::invalid_operation, span, std::move(message)};
    }

    EvaluationResult<Outcome> read(EntRef region, Frame& frame) {
        if (frame.split(region.id)) {
            auto type = ctx.region_of(region.id)->type;
            ConstantElements result{type, {}};
            const auto& structure = type_as<Struct>(ctx[type]);
            for (auto field : structure.fields) {
                auto item = read({*ctx.find_field_place(region.id, field), region.span}, frame);
                if (!item)
                    return item.error();
                result.elements.push_back(item->value);
            }
            return Outcome{std::make_shared<const ConstantElements>(std::move(result))};
        }
        auto slot = frame.slot(region.id);
        if (!slot) {
            if (auto field = std::get_if<FieldPlace>(&ctx[region.id])) {
                auto base = eval({field->base, region.span}, frame);
                if (!base || base->target)
                    return base;
                auto product = std::get_if<std::shared_ptr<const ConstantElements>>(&base->value);
                if (!product)
                    return error(region.span, "expected a struct value");
                return Outcome{(*product)->elements[ctx.field_position(*field)]};
            }
            return RuntimeDependency{region.span, "expected a compile-time constant"};
        }
        if (!*slot)
            return error(region.span, "read of uninitialized region");
        return Outcome{**slot};
    }

    EvaluationResult<std::monostate> store_region(EntRef region, const Constant& value, Frame& frame,
                        bool initializing = false) {
        if (frame.split(region.id)) {
            const auto& structure = type_as<Struct>(ctx[ctx.region_of(region.id)->type]);
            const auto& fields = (*std::get_if<std::shared_ptr<const ConstantElements>>(&value))->elements;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                auto field = ctx.find_field_place(region.id, structure.fields[i]);
                if (auto status = store_region({*field, region.span}, fields[i], frame, initializing); !status)
                    return status;
            }
            return std::monostate{};
        }
        auto slot = frame.slot(region.id);
        if (!slot)
            return RuntimeDependency{region.span, "cannot write runtime region at compile time"};
        if (*slot) {
            if (initializing)
                return error(region.span, "field already initialized in this construction");
            if (!ctx.writable(region.id))
                return error(region.span, "cannot modify immutable region");
        }
        *slot = value;
        return std::monostate{};
    }

    static std::uint64_t scalar_bits(const Constant& value) {
        if (auto number = std::get_if<Number>(&value))
            return number->bits;
        return std::get<bool>(value);
    }

    struct Place {
        EntRef root;
        const UnionMember* member{};
        std::vector<EntRef> indices;
        std::vector<Constant> offsets;
    };

    EvaluationResult<std::variant<Place, Outcome>> resolve_place(EntRef target, Frame& frame) {
        Place place{target};
        auto& root = place.root;
        place.member = std::get_if<UnionMember>(&ctx[root.id]);
        if (place.member)
            root = place.member->base;
        std::vector<PlaceIndex> path;
        while (!frame.slot(root.id)) {
            auto projection = ctx.place_projection(root);
            if (!projection)
                break;
            path.push_back(projection->index);
            root = projection->base;
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            place.indices.push_back(it->source);
            if (it->field_position) {
                place.offsets.emplace_back(Number{ValueType::usize, *it->field_position});
            } else {
                auto value = eval(it->source, frame);
                if (!value)
                    return value.error();
                if (value->target)
                    return std::variant<Place, Outcome>{*value};
                place.offsets.push_back(value->value);
            }
        }
        return std::variant<Place, Outcome>{std::move(place)};
    }

    EvaluationResult<Constant> select(const Place& place, const Constant& root) const {
        auto value = &root;
        for (std::size_t i = 0; i < place.offsets.size(); ++i) {
            auto elements = std::get_if<std::shared_ptr<const ConstantElements>>(value);
            auto index = elements ? checked_index(place.offsets[i], (*elements)->elements.size())
                                  : std::nullopt;
            if (!index)
                return error(place.indices[i].span, "array index out of bounds");
            value = &(*elements)->elements[*index];
        }
        return *value;
    }

    EvaluationResult<Constant> member_value(const UnionMember& member, const Constant& value,
                                  Span span) const {
        auto storage = std::get<ConstantUnion>(value).storage;
        auto type = isvm::value_representation(member.member, ctx);
        if (storage.initialized < representation_bytes(type))
            return error(span, "read of uninitialized union bytes");
        auto bits = storage.read(type);
        if (!bits)
            return error(span, "invalid union member representation");
        if (type == ValueType::boolean)
            return Constant{*bits != 0};
        return Constant{Number{type, *bits}};
    }

    EvaluationResult<Outcome> write_place(const Place& place, EntRef target, const Constant& source,
                                Frame& frame, bool initializing) {
        if (place.indices.empty() && !place.member) {
            if (auto status = store_region(place.root, source, frame, initializing); !status)
                return status.error();
            return Outcome{};
        }
        if (initializing || !ctx.writable(target.id))
            return error(target.span, "cannot modify immutable region");

        auto base = read(place.root, frame);
        if (!base || base->target)
            return base;
        auto replacement = source;
        if (place.member) {
            auto value = select(place, base->value);
            if (!value)
                return value.error();
            auto updated = std::get<ConstantUnion>(*value);
            if (!updated.storage.write(isvm::value_representation(place.member->member, ctx), scalar_bits(replacement)))
                return error(target.span, "invalid union write");
            replacement = updated;
        }
        auto updated = replace_element(base->value, place.indices, place.offsets, replacement);
        if (!updated)
            return updated.error();
        if (auto status = store_region(place.root, *updated, frame); !status)
            return status.error();
        return Outcome{};
    }

    EvaluationResult<Outcome> store(const Assign& assignment, Frame& frame) {
        auto source = eval(assignment.source, frame);
        if (!source || source->target)
            return source;
        auto location = resolve_place(assignment.target, frame);
        if (!location)
            return location.error();
        if (auto exit = std::get_if<Outcome>(&*location))
            return *exit;
        auto written = write_place(std::get<Place>(*location), assignment.target, source->value,
                                   frame, assignment.initializing);
        if (!written || written->target)
            return written;
        return source;
    }

    EvaluationResult<Outcome> update(const Update& op, Span span, Frame& frame) {
        auto location = resolve_place(op.target, frame);
        if (!location)
            return location.error();
        if (auto exit = std::get_if<Outcome>(&*location))
            return *exit;
        const auto& place = std::get<Place>(*location);
        auto root = read(place.root, frame);
        if (!root || root->target)
            return root;
        auto prior = select(place, root->value);
        if (!prior)
            return prior.error();
        if (place.member) {
            prior = member_value(*place.member, *prior, span);
            if (!prior)
                return prior.error();
        }
        auto rhs = eval(op.operand, frame);
        if (!rhs || rhs->target)
            return rhs;
        auto result = calculate(op.op, std::get<Number>(*prior), std::get<Number>(rhs->value));
        if (auto message = std::get_if<std::string>(&result))
            return error(span, *message);
        Constant next{std::get<Number>(result)};
        auto write = write_place(place, op.target, next, frame, false);
        if (!write || write->target)
            return write;
        return Outcome{op.old_value ? *prior : next};
    }

    EvaluationResult<Outcome> execute_block(const SemTree& scope, Frame& outer) {
        Frame local{{}, &outer};
        std::vector<EntRef> deferred;
        auto execute = [&]() -> EvaluationResult<Outcome> {
            for (const auto& stmt : scope.statements) {
                if (auto decl = std::get_if<Declare>(&stmt)) {
                    auto& slot = local.slots[decl->region.id];
                    if (decl->components)
                        local.split_structs.insert(decl->region.id);
                    if (decl->initial) {
                        auto value = eval(*decl->initial, local);
                        if (!value || value->target)
                            return value;
                        slot = value->value;
                    }
                } else if (auto assign = std::get_if<Assign>(&stmt)) {
                    auto value = store(*assign, local);
                    if (!value || value->target)
                        return value;
                } else if (auto default_value = std::get_if<Default>(&stmt)) {
                    auto slot = local.slot(default_value->target.id);
                    if (!slot)
                        return error(default_value->target.span, "default requires a stored field");
                    if (!*slot) {
                        auto value = eval(default_value->source, local);
                        if (!value || value->target)
                            return value;
                        *slot = value->value;
                    }
                } else if (const auto* action = std::get_if<Defer>(&stmt)) {
                    deferred.push_back(action->value);
                } else if (auto effect = std::get_if<DoStmt>(&stmt)) {
                    auto value = eval(effect->value, local);
                    if (!value || value->target)
                        return value;
                }
            }
            if (scope.tail)
                return eval(*scope.tail, local);
            return Outcome{};
        };
        auto outcome = execute();
        if (outcome)
            for (auto action = deferred.rbegin(); action != deferred.rend(); ++action) {
                auto result = eval(*action, local);
                if (!result || result->target)
                    return result;
            }
        return outcome;
    }

    EvaluationResult<Outcome> block(const SemTree& scope, Frame& outer) {
        auto outcome = execute_block(scope, outer);
        if (scope.done_target && outcome && outcome->target == scope.done_target)
            return Outcome{outcome->value};
        return outcome;
    }

    EvaluationResult<Outcome> eval_expr(const Expr& expression, Span span, Frame& frame) {
        const auto& as = expression.as;
        if (auto assignment = std::get_if<Assign>(&as))
            return store(*assignment, frame);
        if (auto assignment = std::get_if<AssignmentExpr>(&as))
            return block(assignment->program, frame);
        if (auto operation = std::get_if<Update>(&as))
            return update(*operation, span, frame);
        if (auto match = std::get_if<Match>(&as))
            return block(match->program, frame);
        if (auto component = std::get_if<EnumComponent>(&as)) {
            auto subject = eval(component->subject, frame);
            if (!subject || subject->target)
                return subject;
            const auto& value = *std::get<std::shared_ptr<const ConstantElements>>(subject->value);
            if (component->tag)
                return Outcome{Number{ValueType::usize, std::get<EnumVariant>(ctx[*value.variant]).index}};
            return Outcome{value.elements.front()};
        }
        if (auto length = std::get_if<Length>(&as)) {
            auto value = eval(length->operand, frame);
            if (!value || value->target)
                return value;
            const auto& elements = *std::get<std::shared_ptr<const ConstantElements>>(value->value);
            return Outcome{Number{ValueType::usize, elements.elements.size()}};
        }
        if (auto slice = std::get_if<SliceRange>(&as)) {
            auto value = eval(slice->base, frame);
            if (!value || value->target)
                return value;
            const auto& elements = std::get<std::shared_ptr<const ConstantElements>>(value->value)->elements;
            std::size_t lower = 0;
            std::size_t upper = elements.size();
            for (auto [bound, index] : {std::pair{slice->lower, &lower}, std::pair{slice->upper, &upper}}) {
                if (!bound)
                    continue;
                auto offset = eval(*bound, frame);
                if (!offset || offset->target)
                    return offset;
                auto position = checked_index(offset->value, elements.size() + 1);
                if (!position)
                    return error(bound->span, "slice bounds out of range");
                *index = *position;
            }
            if (lower > upper)
                return error(span, "slice bounds out of range");
            ConstantElements result{expression.type, {elements.begin() + lower, elements.begin() + upper}};
            return Outcome{std::make_shared<const ConstantElements>(std::move(result))};
        }
        if (std::holds_alternative<Address>(as))
            return RuntimeDependency{span, "pointer requires runtime storage"};
        if (auto branch = std::get_if<Conditional>(&as)) {
            auto condition = eval(branch->condition, frame);
            if (!condition || condition->target)
                return condition;
            return eval(std::get<bool>(condition->value) ? branch->consequent : branch->alternative,
                        frame);
        }
        if (std::holds_alternative<FnCall>(as) || std::holds_alternative<Assert>(as))
            return RuntimeDependency{span, "fn calls are only allowed at runtime"};
        if (auto exit = std::get_if<Exit>(&as)) {
            auto outcome = eval(exit->value, frame);
            if (!outcome || outcome->target)
                return outcome;
            return Outcome{outcome->value, exit->target, exit->kind};
        }
        if (auto loop = std::get_if<While>(&as)) {
            for (;;) {
                if (loop->condition) {
                    auto condition = eval(*loop->condition, frame);
                    if (!condition || condition->target)
                        return condition;
                    if (!std::get<bool>(condition->value))
                        return eval(loop->alternative, frame);
                }
                auto result = eval(loop->body, frame);
                if (!result)
                    return result.error();
                if (result->target) {
                    if (result->target != loop->target)
                        return result;
                    if (result->kind == ExitKind::break_)
                        return Outcome{result->value};
                }
            }
        }
        if (auto comparison = std::get_if<Comparison>(&as)) {
            auto lhs = eval(comparison->lhs, frame);
            if (!lhs || lhs->target)
                return lhs;
            auto rhs = eval(comparison->rhs, frame);
            if (!rhs || rhs->target)
                return rhs;
            if (auto str = std::get_if<std::string>(&lhs->value)) {
                bool equal = *str == std::get<std::string>(rhs->value);
                return Outcome{Constant{comparison->relation == Relation::equal ? equal : !equal}};
            }
            if (auto truth = std::get_if<bool>(&lhs->value))
                return Outcome{
                    Constant{compare(comparison->relation, *truth, std::get<bool>(rhs->value))}};
            return Outcome{compare(comparison->relation, std::get<Number>(lhs->value),
                                   std::get<Number>(rhs->value))};
        }
        if (auto step = std::get_if<SpanStride>(&as)) {
            auto high = eval(step->high, frame);
            if (!high || high->target)
                return high;
            auto low = eval(step->low, frame);
            if (!low || low->target)
                return low;
            return Outcome{on_stride(std::get<Number>(high->value),
                                     std::get<Number>(low->value), step->stride)};
        }
        if (auto access = std::get_if<Read>(&as))
            return read({access->region, span}, frame);
        if (auto expr = std::get_if<BinaryExpr>(&as)) {
            auto lhs = eval(expr->lhs, frame);
            if (!lhs || lhs->target)
                return lhs;
            auto rhs = eval(expr->rhs, frame);
            if (!rhs || rhs->target)
                return rhs;

            auto result = calculate(expr->op, std::get<Number>(lhs->value),
                                    std::get<Number>(rhs->value));
            if (auto message = std::get_if<std::string>(&result))
                return error(expr->location, *message);
            return Outcome{std::get<Number>(result)};
        }
        return error(span, "expected a compile-time expression");
    }

public:
    Evaluator(const Compctx& store, Evaluations* trace) : ctx(store), trace(trace) {}

    EvaluationResult<Outcome> eval(EntRef use, Frame& frame) {
        if (remaining_steps == 0)
            return error(use.span, "compile-time evaluation step limit exceeded");
        --remaining_steps;

        const auto& compent = ctx[use.id];
        if (auto literal = std::get_if<Literal>(&compent))
            return std::visit([](auto value) { return Outcome{Constant{value}}; }, literal->value);
        if (has_type<Unit>(compent))
            return Outcome{};
        auto outcome = [&]() -> EvaluationResult<Outcome> {
            auto collect = [&](ConstantElements result, std::span<const EntRef> parts) -> EvaluationResult<Outcome> {
                result.elements.reserve(parts.size());
                for (auto part : parts) {
                    auto item = eval(part, frame);
                    if (!item || item->target)
                        return item;
                    result.elements.push_back(item->value);
                }
                return Outcome{std::make_shared<const ConstantElements>(std::move(result))};
            };
            if (auto init = std::get_if<ArrayInit>(&compent))
                return init->program ? block(*init->program, frame)
                                     : collect({init->type, {}}, init->elements);
            if (auto init = std::get_if<TupleInit>(&compent))
                return collect({init->type, {}}, init->parts);
            if (auto init = std::get_if<InstanceInit>(&compent))
                return block(init->program, frame);
            if (auto init = std::get_if<StructInit>(&compent)) {
                const auto& fields = type_as<Struct>(ctx[init->type]).fields;
                std::vector<EntRef> arguments;
                arguments.reserve(fields.size());
                for (std::size_t i = 0; i < fields.size(); ++i) {
                    auto initial = ctx.field_initializer(fields[i], init->arguments, i, use.span);
                    if (!initial)
                        return error(use.span, "struct value requires every field to be initialized");
                    arguments.push_back(*initial);
                }
                return collect({init->type, {}}, arguments);
            }
            if (auto init = std::get_if<EnumInit>(&compent)) {
                const auto& variant = std::get<EnumVariant>(ctx[init->variant]);
                auto parts = init->payload ? std::span<const EntRef>(&*init->payload, 1) :
                                              std::span<const EntRef>{};
                if (init->payload && variant.payload == Compctx::unit) {
                    auto unit = eval(*init->payload, frame);
                    if (!unit || unit->target)
                        return unit;
                    parts = {};
                }
                return collect({variant.owner, {}, init->variant}, parts);
            }
            if (auto init = std::get_if<UnionInit>(&compent)) {
                ConstantUnion result{init->type, {}};
                if (init->initial) {
                    auto value = eval(*init->initial, frame);
                    if (!value || value->target)
                        return value;
                    if (!result.storage.write(isvm::value_representation(init->initial->id, ctx), scalar_bits(value->value)))
                        return error(use.span, "invalid union initializer");
                }
                return Outcome{result};
            }
            if (auto member = std::get_if<UnionMember>(&compent)) {
                auto base = eval(member->base, frame);
                if (!base || base->target)
                    return base;
                auto value = member_value(*member, base->value, use.span);
                if (!value)
                    return value.error();
                return Outcome{*value};
            }
            if (std::holds_alternative<Dereference>(compent))
                return RuntimeDependency{use.span, "pointer requires runtime storage"};
            if (auto index = std::get_if<ArrayIndex>(&compent)) {
                auto base = eval(index->base, frame);
                if (!base || base->target)
                    return base;
                auto offset = eval(index->index, frame);
                if (!offset || offset->target)
                    return offset;
                const auto& array = std::get<std::shared_ptr<const ConstantElements>>(base->value);
                auto position = checked_index(offset->value, array->elements.size());
                if (!position)
                    return error(index->index.span, "array index out of bounds");
                return Outcome{array->elements[*position]};
            }
            if (auto scope = std::get_if<Scope>(&compent))
                return block(scope->body, frame);
            if (auto expr = std::get_if<Expr>(&compent))
                return eval_expr(*expr, use.span, frame);
            if (ctx.region_of(use.id))
                return read(use, frame);
            return error(use.span, "expected a compile-time constant");
        }();
        if (trace && outcome && !outcome->target) {
            std::visit([&](const auto& value) {
                if constexpr (std::is_constructible_v<EvalValue, decltype(value)>)
                    observe(*trace, use.id, EvalValue{value});
            }, outcome->value);
        }
        return outcome;
    }
};

CompentRef materialize(const Constant& value, Span span, Compctx& ctx) {
    return std::visit([&](const auto& item) -> CompentRef {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
            return Compctx::unit;
        } else if constexpr (std::is_same_v<T, bool>) {
            return Compctx::boolean(item);
        } else if constexpr (std::is_same_v<T, std::shared_ptr<const ConstantElements>>) {
            std::vector<EntRef> elements;
            elements.reserve(item->elements.size());
            for (const auto& element : item->elements)
                elements.push_back({materialize(element, span, ctx), span});
            std::vector<CompentRef> parts;
            if (item->variant)
                parts.push_back(*item->variant);
            for (auto element : elements)
                parts.push_back(element.id);
            auto representation = [&]() -> Compent {
                if (item->variant)
                    return EnumInit{*item->variant, elements.empty() ? std::nullopt :
                                                                     std::optional{elements.front()}};
                if (has_type<Tuple>(ctx[item->type]))
                    return TupleInit{item->type, std::move(elements)};
                if (has_type<Struct>(ctx[item->type]))
                    return StructInit{item->type, std::move(elements)};
                if (auto view = type_if<Slice>(&ctx[item->type])) {
                    auto base_type = ctx.intern_type(Array{view->element,
                                                        static_cast<std::int64_t>(elements.size())});
                    auto id = ctx.intern_constant(base_type, parts, ArrayInit{base_type, std::move(elements)});
                    return Expr{item->type, SliceRange{{id, span}, {}, {}}};
                }
                return ArrayInit{item->type, std::move(elements)};
            }();
            return ctx.intern_constant(item->type, std::move(parts), std::move(representation));
        } else if constexpr (std::is_same_v<T, ConstantUnion>) {
            std::optional<EntRef> value;
            if (item.storage.initialized != 0) {
                auto size = item.storage.initialized;
                auto type = size == 8 ? ValueType::u64 : size == 4 ? ValueType::u32 :
                            size == 2 ? ValueType::u16 : ValueType::u8;
                value = EntRef{ctx.intern_literal(Number{type, item.storage.bits}), span};
            }
            std::vector<CompentRef> parts;
            if (value)
                parts.push_back(value->id);
            return ctx.intern_constant(item.type, std::move(parts), UnionInit{item.type, value});
        } else {
            return ctx.intern_literal(item);
        }
    }, value);
}
} // namespace

Diag evaluation_diagnostic(const EvaluationFailure& failure) {
    if (auto dependency = std::get_if<RuntimeDependency>(&failure))
        return dependency->diagnostic();
    return std::get<Diag>(failure);
}

EvaluationResult<CompentRef> evaluate(EntRef use, Compctx& ctx, Evaluations* trace) {
    const auto& subject = ctx[use.id];
    if (std::holds_alternative<Literal>(subject))
        return use.id;
    if (has_type<Unit>(subject))
        return Compctx::unit;

    // A scalar operation over literals needs neither an evaluation frame nor a
    // recursive walk. Keep the normal path when the caller records evaluations.
    if (!trace) {
        if (const auto* expression = std::get_if<Expr>(&subject)) {
            if (const auto* binary = std::get_if<BinaryExpr>(&expression->as)) {
                const auto* left = std::get_if<Literal>(&ctx[binary->lhs.id]);
                const auto* right = std::get_if<Literal>(&ctx[binary->rhs.id]);
                if (left && right) {
                    auto result = calculate(binary->op, std::get<Number>(left->value),
                                            std::get<Number>(right->value));
                    if (const auto* message = std::get_if<std::string>(&result))
                        return Diag{DiagId::invalid_operation, binary->location, *message};
                    return ctx.intern_literal(std::get<Number>(result));
                }
            }
            if (const auto* comparison = std::get_if<Comparison>(&expression->as)) {
                const auto* left = std::get_if<Literal>(&ctx[comparison->lhs.id]);
                const auto* right = std::get_if<Literal>(&ctx[comparison->rhs.id]);
                if (left && right && std::holds_alternative<Number>(left->value))
                    return Compctx::boolean(compare(comparison->relation,
                        std::get<Number>(left->value), std::get<Number>(right->value)));
            }
        }
    }
    Frame frame;
    Evaluations evaluations;
    auto value = Evaluator(ctx, trace ? &evaluations : nullptr).eval(use, frame);
    if (!value)
        return value.error();
    if (value->target)
        return Diag{DiagId::invalid_operation, use.span,
                    "control transfer escapes compile-time evaluation"};
    if (trace)
        for (const auto& [compent, result] : evaluations)
            observe(*trace, compent, result);
    return materialize(value->value, use.span, ctx);
}
} // namespace islang
