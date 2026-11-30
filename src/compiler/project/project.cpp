#include "project.hpp"
#include "compiler/semantic/captures.hpp"

namespace islang {
namespace {
Diag invalid(Span span, std::string message) {
    return {DiagId::invalid_operation, span, std::move(message)};
}

class Projection {
    const Compctx& ctx;
    const FnCaptures captures;
    lir::Module    module;
    lir::Fn        routine;

    // Calls refer to fn indices. Discover callees while projecting each routine.
    std::map<CompentRef, std::size_t> fn_indices;
    std::vector<EntRef>               fns;

    struct Local {
        std::size_t slot;
        bool        initialized;
        bool        possibly_initialized;
        bool        components{};
    };

    using Locals = std::map<CompentRef, Local>;
    Locals locals;
    std::vector<std::vector<std::size_t>> block_slots;

    void close_blocks(std::size_t depth, Span span) {
        for (auto i = block_slots.size(); i > depth; --i)
            for (auto slot : block_slots[i - 1])
                routine.code.push_back({lir::CloseLocal{slot}, span});
    }

    std::size_t local_slot() {
        auto slot = routine.slots++;
        if (!block_slots.empty())
            block_slots.back().push_back(slot);
        return slot;
    }

    struct ExitTarget {
        std::size_t              mark;
        std::size_t              depth;
        std::size_t              repeat{};
        std::vector<std::size_t> jumps;
        std::optional<Locals>    incoming;
        std::optional<Locals>    backedges;
    };

    std::map<ExitId, ExitTarget> exits;

    static void merge_locals(Locals& left, const Locals& right) {
        for (auto it = left.begin(); it != left.end();) {
            auto other = right.find(it->first);
            if (other == right.end()) {
                it = left.erase(it);
                continue;
            }
            it->second.initialized          &= other->second.initialized;
            it->second.possibly_initialized |= other->second.possibly_initialized;
            ++it;
        }
    }

    void begin_target(ExitId id, Span span) {
        auto mark = routine.slots++;
        routine.code.push_back({lir::MarkStack{mark}, span});
        exits.emplace(id, ExitTarget{mark, block_slots.size()});
    }

    void end_target(ExitId id, bool normal_exit) {
        auto target = exits.extract(id);
        for (auto jump : target.mapped().jumps)
            std::get<lir::Jump>(routine.code[jump].op).target = routine.code.size();
        if (auto& incoming = target.mapped().incoming) {
            if (normal_exit)
                merge_locals(locals, *incoming);
            else
                locals = std::move(*incoming);
        }
    }

    bool completes(EntRef value) const {
        return ctx.type_of_value(value.id) != Compctx::never_type;
    }

    Status project_exit(const Exit& exit, Span span) {
        auto target = exits.find(exit.target);
        if (target == exits.end())
            return invalid(span, "control transfer has no active target");
        if (auto status = value(exit.value); !status)
            return status;
        if (!completes(exit.value))
            return std::monostate{};

        if (exit.kind != ExitKind::return_)
            close_blocks(target->second.depth, span);
        auto keep = ctx.value_type(exit.value.id) != ValueType::unit;
        routine.code.push_back({lir::UnwindStack{target->second.mark, keep}, span});
        if (exit.kind == ExitKind::return_) {
            emit_return(ctx.value_type(exit.value.id), span);
        } else if (exit.kind == ExitKind::continue_) {
            auto& backedges = target->second.backedges;
            if (backedges)
                merge_locals(*backedges, locals);
            else
                backedges = locals;
            routine.code.push_back({lir::Jump{target->second.repeat}, span});
        } else {
            auto& incoming = target->second.incoming;
            if (incoming)
                merge_locals(*incoming, locals);
            else
                incoming = locals;
            target->second.jumps.push_back(routine.code.size());
            routine.code.push_back({lir::Jump{}, span});
        }
        return std::monostate{};
    }

    std::map<CompentRef, std::size_t> statics;

    std::size_t static_slot(CompentRef id) {
        auto [slot, inserted] = statics.try_emplace(id, module.static_initializers.size());
        if (inserted) {
            const auto& region  = std::get<Region>(ctx[id]);
            const auto& initial = std::get<Literal>(ctx[region.initial->id]);
            module.static_initializers.push_back(initial.value);
        }
        return slot->second;
    }

    Status write(EntRef target, bool initializing = false) {
        if (const auto* region = ctx.region_of(target.id); region && region->is_static) {
            if (!ctx.writable(target.id))
                return invalid(target.span, "cannot modify immutable region");
            routine.code.push_back({lir::StStatic{static_slot(target.id)}, target.span});
            return std::monostate{};
        }

        auto it = locals.find(target.id);
        if (it == locals.end())
            return invalid(target.span, "assignment requires a local region");
        if (it->second.components) {
            const auto& structure = std::get<Struct>(ctx[ctx.region_of(target.id)->type]);
            auto temporary = routine.slots++;
            routine.code.push_back({lir::StV{temporary}, target.span});
            for (std::size_t i = 0; i < structure.fields.size(); ++i) {
                auto field = ctx.find_field_place(target.id, structure.fields[i]);
                routine.code.push_back({lir::LdV{temporary}, target.span});
                push_index(i, target.span);
                routine.code.push_back({lir::ArrayGet{}, target.span});
                if (auto status = write({*field, target.span}, initializing); !status)
                    return status;
            }
            return std::monostate{};
        }
        if (it->second.possibly_initialized) {
            if (initializing)
                return invalid(target.span, "field may already be initialized in this construction");
            if (!ctx.writable(target.id))
                return invalid(target.span, "cannot modify immutable region");
        }
        routine.code.push_back({lir::StV{it->second.slot}, target.span});
        it->second.initialized = it->second.possibly_initialized = true;
        return std::monostate{};
    }

    void push_index(std::size_t position, Span span) {
        routine.code.push_back({lir::Push{Number{ValueType::usize, position}}, span});
    }

    lir::MakeProduct layout(const Tuple& tuple) const {
        lir::MakeProduct result;
        for (auto part : tuple.parts)
            result.parts.push_back(ctx.value_type_of(part));
        return result;
    }

    lir::MakeProduct layout(const Struct& structure) const {
        lir::MakeProduct result;
        for (auto field : structure.fields)
            result.parts.push_back(ctx.value_type(field));
        return result;
    }

    Status read(EntRef region) {
        if (ctx.region_of(region.id)->is_static) {
            routine.code.push_back({lir::LdStatic{static_slot(region.id)}, region.span});
            return std::monostate{};
        }
        auto local = locals.find(region.id);
        if (local == locals.end()) {
            auto field = std::get_if<FieldPlace>(&ctx[region.id]);
            if (!field)
                return invalid(region.span, "region has no instance in this frame");
            if (auto status = value({field->base, region.span}); !status)
                return status;
            push_index(ctx.field_position(*field), region.span);
            routine.code.push_back({lir::ArrayGet{}, region.span});
            return std::monostate{};
        }
        if (local->second.components) {
            const auto& structure = std::get<Struct>(ctx[ctx.region_of(region.id)->type]);
            for (auto field : structure.fields) {
                auto place = ctx.find_field_place(region.id, field);
                if (auto status = read({*place, region.span}); !status)
                    return status;
            }
            routine.code.push_back({layout(structure), region.span});
            return std::monostate{};
        }
        if (!local->second.initialized)
            return invalid(region.span, "read of uninitialized region");
        routine.code.push_back({lir::LdV{local->second.slot}, region.span});
        return std::monostate{};
    }

    Status conditional(const Conditional& branch) {
        if (auto status = value(branch.condition); !status)
            return status;

        auto entry     = locals;
        auto otherwise = routine.code.size();
        routine.code.push_back({lir::JumpFalse{}, branch.condition.span});
        if (auto status = value(branch.consequent); !status)
            return status;
        auto                       consequent = std::move(locals);
        std::optional<std::size_t> join;
        if (completes(branch.consequent)) {
            join = routine.code.size();
            routine.code.push_back({lir::Jump{}, branch.consequent.span});
        }
        std::get<lir::JumpFalse>(routine.code[otherwise].op).target = routine.code.size();

        locals = entry;
        if (auto status = value(branch.alternative); !status)
            return status;

        // A branch that transfers control contributes no state to this join.
        bool then_reaches_join = completes(branch.consequent);
        bool else_reaches_join = completes(branch.alternative);
        if (then_reaches_join && else_reaches_join)
            merge_locals(locals, consequent);
        else if (then_reaches_join)
            locals = std::move(consequent);

        // Keep just the regions in scope before the conditional.
        for (auto it = locals.begin(); it != locals.end();) {
            if (!entry.contains(it->first))
                it = locals.erase(it);
            else
                ++it;
        }
        if (join)
            std::get<lir::Jump>(routine.code[*join].op).target = routine.code.size();
        return std::monostate{};
    }

    Status match_expr(const Match& match, Span span) {
        if (auto status = value(match.subject); !status)
            return status;
        auto subject = routine.slots++;
        routine.code.push_back({lir::StV{subject}, span});
        auto entry = locals;
        std::optional<Locals> incoming;
        std::vector<std::size_t> joins;
        for (std::size_t i = 0; i < match.arms.size(); ++i) {
            const auto& arm = match.arms[i];
            locals = entry;
            std::optional<std::size_t> next;
            // Exhaustiveness guarantees that the last arm covers every remaining tag.
            if (i + 1 != match.arms.size()) {
                routine.code.push_back({lir::LdV{subject}, span});
                push_index(0, span);
                routine.code.push_back({lir::ArrayGet{}, span});
                push_index(*arm.ordinal, span);
                routine.code.push_back({lir::Compare{Relation::equal, ValueType::usize}, span});
                next = routine.code.size();
                routine.code.push_back({lir::JumpFalse{}, span});
            }
            block_slots.emplace_back();
            if (arm.binding) {
                auto slot = local_slot();
                routine.code.push_back({lir::LdV{subject}, span});
                push_index(1, span);
                routine.code.push_back({lir::ArrayGet{}, span});
                routine.code.push_back({lir::StV{slot}, span});
                locals.emplace(*arm.binding, Local{slot, true, true});
            }
            if (auto status = value(arm.value); !status)
                return status;
            if (completes(arm.value)) {
                close_blocks(block_slots.size() - 1, arm.value.span);
                auto outgoing = entry;
                for (auto& [id, local] : outgoing)
                    local = locals.at(id);
                if (incoming)
                    merge_locals(*incoming, outgoing);
                else
                    incoming = std::move(outgoing);
                if (next) {
                    joins.push_back(routine.code.size());
                    routine.code.push_back({lir::Jump{}, span});
                }
            }
            block_slots.pop_back();
            if (next)
                std::get<lir::JumpFalse>(routine.code[*next].op).target = routine.code.size();
        }
        for (auto join : joins)
            std::get<lir::Jump>(routine.code[join].op).target = routine.code.size();
        locals = incoming ? std::move(*incoming) : std::move(entry);
        return std::monostate{};
    }

    Status while_expr(const While& loop, Span span) {
        auto entry = locals;

        if (loop.target)
            begin_target(*loop.target, span);
        auto repeat = routine.code.size();
        if (loop.target)
            exits.at(*loop.target).repeat = repeat;

        std::optional<std::size_t> condition_exit;
        if (loop.condition) {
            if (auto status = value(*loop.condition); !status)
                return status;
            condition_exit = routine.code.size();
            routine.code.push_back({lir::JumpFalse{}, loop.condition->span});
        }
        auto after_condition = locals;

        if (auto status = statement(DoStmt{loop.body}); !status)
            return status;
        std::optional<Locals> backedges;
        if (loop.target)
            backedges = std::move(exits.at(*loop.target).backedges);
        if (completes(loop.body)) {
            routine.code.push_back({lir::Jump{repeat}, loop.body.span});
            if (backedges)
                merge_locals(*backedges, locals);
            else
                backedges = locals;
        }

        // Initializing an outer immutable region is safe on an exit edge.
        // A backedge that initialized it could reenter the same write.
        if (backedges) {
            for (const auto& [id, state] : entry) {
                auto backedge = backedges->find(id);
                if (!state.possibly_initialized && backedge != backedges->end() &&
                    backedge->second.possibly_initialized && !ctx.writable(id))
                    return invalid(span, "loop can initialize an immutable region more than once");
            }
        }

        if (condition_exit) {
            std::get<lir::JumpFalse>(routine.code[*condition_exit].op).target = routine.code.size();
            // The condition runs on both paths. The body can execute zero times.
            if (backedges) {
                for (auto& [id, local] : after_condition) {
                    if (auto state = backedges->find(id); state != backedges->end())
                        local.possibly_initialized |= state->second.possibly_initialized;
                }
            }
        }
        locals = std::move(after_condition);

        if (condition_exit) {
            if (auto status = value(loop.alternative); !status)
                return status;
        }
        if (loop.target)
            end_target(*loop.target, condition_exit && completes(loop.alternative));
        return std::monostate{};
    }

    std::size_t fn_index(EntRef reference) {
        auto [index, added] = fn_indices.try_emplace(reference.id, fns.size());
        if (added)
            fns.push_back(reference);
        return index->second;
    }

    Status fn_value(EntRef operand) {
        lir::FnValue closure{fn_index(operand), {}};
        for (auto region : captures.at(operand.id)) {
            auto local = locals.find(region);
            if (local == locals.end())
                return invalid(operand.span, "captured region has no instance in this frame");
            if (local->second.components || !local->second.initialized)
                return invalid(operand.span, "capture requires an initialized, directly stored region");
            closure.captures.push_back(local->second.slot);
        }
        routine.code.push_back({std::move(closure), operand.span});
        return std::monostate{};
    }

    Status call_fn(const FnCall& invocation, Span span) {
        const bool direct = std::holds_alternative<Fn>(ctx[invocation.callee.id]) &&
                            captures.at(invocation.callee.id).empty();
        if (!direct) {
            if (auto status = value(invocation.callee); !status)
                return status;
        }
        for (auto argument : invocation.arguments) {
            if (auto status = value(argument); !status)
                return status;
        }
        lir::Op op = direct ? lir::Op{lir::FnCall{fn_index(invocation.callee)}} :
                              lir::Op{lir::IndirectCall{invocation.arguments.size()}};
        routine.code.push_back({op, span});
        return std::monostate{};
    }

    using Pending = std::vector<std::variant<EntRef, lir::Lir>>;

    Status project_expr(const ExprAs& expr, Span span, Pending& pending) {
        if (auto range = std::get_if<SliceRange>(&expr)) {
            pending.emplace_back(lir::Lir{lir::MakeSlice{range->lower.has_value(),
                                                       range->upper.has_value()}, span});
            if (range->upper)
                pending.emplace_back(*range->upper);
            if (range->lower)
                pending.emplace_back(*range->lower);
            pending.emplace_back(range->base);
            return std::monostate{};
        }
        if (auto length = std::get_if<Length>(&expr)) {
            pending.emplace_back(lir::Lir{lir::Length{}, span});
            pending.emplace_back(length->operand);
            return std::monostate{};
        }
        if (auto assignment = std::get_if<AssignmentExpr>(&expr))
            return body(assignment->program, span, true);
        if (auto assignment = std::get_if<Assign>(&expr))
            return assign(*assignment, true);
        if (auto change = std::get_if<Update>(&expr))
            return project_update(*change, span);
        if (auto address = std::get_if<Address>(&expr))
            return pointer_to(address->place);
        if (auto match = std::get_if<Match>(&expr))
            return match_expr(*match, span);
        if (auto branch = std::get_if<Conditional>(&expr))
            return conditional(*branch);
        if (auto call = std::get_if<FnCall>(&expr))
            return call_fn(*call, span);

        if (auto assertion = std::get_if<Assert>(&expr)) {
            pending.emplace_back(lir::Lir{lir::Assert{}, span});
            pending.emplace_back(assertion->condition);
            return std::monostate{};
        }
        if (auto loop = std::get_if<While>(&expr))
            return while_expr(*loop, span);
        if (auto exit = std::get_if<Exit>(&expr))
            return project_exit(*exit, span);

        if (auto comparison = std::get_if<Comparison>(&expr)) {
            pending.emplace_back(lir::Lir{
                lir::Compare{comparison->relation, ctx.value_type(comparison->lhs.id)}, span});
            pending.emplace_back(comparison->rhs);
            pending.emplace_back(comparison->lhs);
        } else if (auto binary = std::get_if<BinaryExpr>(&expr)) {
            pending.emplace_back(
                lir::Lir{lir::BinOp{binary->op, ctx.value_type(binary->lhs.id)}, binary->location});
            pending.emplace_back(binary->rhs);
            pending.emplace_back(binary->lhs);
        } else {
            const auto& read = std::get<Read>(expr);
            return this->read({read.region, span});
        }
        return std::monostate{};
    }

    Status value(EntRef use) {
        // Expand expression descriptions iteratively at each use.
        Pending pending{use};
        while (!pending.empty()) {
            auto next = pending.back();
            pending.pop_back();
            if (auto instruction = std::get_if<lir::Lir>(&next)) {
                routine.code.push_back(*instruction);
                continue;
            }
            auto        operand = std::get<EntRef>(next);
            const auto& compent = ctx[operand.id];
            if (auto literal = std::get_if<Literal>(&compent)) {
                routine.code.push_back({lir::Push{literal->value}, operand.span});
            } else if (std::holds_alternative<Fn>(compent)) {
                if (auto status = fn_value(operand); !status)
                    return status;
            } else if (auto init = std::get_if<ArrayInit>(&compent)) {
                auto element = std::get<Array>(ctx[init->type]).element;
                pending.emplace_back(lir::Lir{
                    lir::MakeArray{ctx.value_type_of(element), init->elements.size()}, operand.span});
                for (auto it = init->elements.rbegin(); it != init->elements.rend(); ++it)
                    pending.emplace_back(*it);
            } else if (auto init = std::get_if<UnionInit>(&compent)) {
                auto type = init->initial ? ctx.value_type(init->initial->id) : ValueType::unavailable;
                pending.emplace_back(lir::Lir{lir::UnionAccess{lir::UnionOp::make, type}, operand.span});
                if (init->initial)
                    pending.emplace_back(*init->initial);
            } else if (auto member = std::get_if<UnionMember>(&compent)) {
                auto type = ctx.value_type(member->member);
                pending.emplace_back(lir::Lir{lir::UnionAccess{lir::UnionOp::read, type}, operand.span});
                pending.emplace_back(member->base);
            } else if (auto init = std::get_if<EnumInit>(&compent)) {
                const auto& variant = std::get<EnumVariant>(ctx[init->variant]);
                lir::MakeProduct layout{{ValueType::usize}};
                if (init->payload)
                    layout.parts.push_back(ctx.value_type_of(variant.payload));
                pending.emplace_back(lir::Lir{std::move(layout), operand.span});
                if (init->payload)
                    pending.emplace_back(*init->payload);
                push_index(variant.index, operand.span);
            } else if (auto tuple = std::get_if<TupleInit>(&compent)) {
                pending.emplace_back(lir::Lir{layout(std::get<Tuple>(ctx[tuple->type])), operand.span});
                for (auto it = tuple->parts.rbegin(); it != tuple->parts.rend(); ++it) {
                    if (ctx.value_type(it->id) == ValueType::unit)
                        pending.emplace_back(lir::Lir{lir::Push{false}, it->span});
                    pending.emplace_back(*it);
                }
            } else if (auto init = std::get_if<InstanceInit>(&compent)) {
                if (auto status = body(init->program, operand.span, true); !status)
                    return status;
            } else if (auto init = std::get_if<StructInit>(&compent)) {
                const auto& structure = std::get<Struct>(ctx[init->type]);
                pending.emplace_back(lir::Lir{layout(structure), operand.span});
                for (auto i = structure.fields.size(); i > 0; --i) {
                    auto position = i - 1;
                    auto initial = position < init->arguments.size()
                        ? std::optional{init->arguments[position]}
                        : ctx.region_of(structure.fields[position])->initial;
                    if (!initial)
                        return invalid(operand.span, "struct value requires every field to be initialized");
                    pending.emplace_back(*initial);
                }
            } else if (auto index = std::get_if<ArrayIndex>(&compent)) {
                if (index->type == Compctx::unit)
                    pending.emplace_back(lir::Lir{lir::Drop{}, operand.span});
                pending.emplace_back(lir::Lir{lir::ArrayGet{}, index->index.span});
                pending.emplace_back(index->index);
                pending.emplace_back(index->base);
            } else if (auto place = std::get_if<Dereference>(&compent)) {
                pending.emplace_back(lir::Lir{lir::ReadPointer{}, operand.span});
                pending.emplace_back(place->pointer);
            } else if (auto expr = std::get_if<Expr>(&compent)) {
                if (auto status = project_expr(expr->as, operand.span, pending); !status)
                    return status;
            } else if (auto scope = std::get_if<Scope>(&compent)) {
                if (auto status = body(scope->body, operand.span, true); !status)
                    return status;
            } else if (ctx.region_of(operand.id)) {
                if (auto status = read(operand); !status)
                    return status;
            } else if (!std::holds_alternative<Unit>(compent)) {
                return invalid(operand.span, "expected runtime value");
            }
        }
        return std::monostate{};
    }

    Status statement(const Declare& op) {
        const auto& region = *ctx.region_of(op.region.id);
        if (op.components) {
            locals.insert_or_assign(op.region.id, Local{0, false, false, true});
            return std::monostate{};
        }
        if (!is_stored_value(ctx.value_type_of(region.type)))
            return invalid(op.region.span, "local type has no runtime storage");
        locals.insert_or_assign(op.region.id, Local{local_slot(), false, false});
        if (!op.initial)
            return std::monostate{};
        return statement(Assign{op.region, *op.initial});
    }

    struct Place {
        EntRef root;
        std::vector<std::variant<EntRef, std::size_t>> indices;
    };

    Place place_path(EntRef target) const {
        Place place{target, {}};
        auto& root = place.root;
        while (!locals.contains(root.id)) {
            if (auto element = std::get_if<ArrayIndex>(&ctx[root.id])) {
                place.indices.push_back(element->index);
                root = element->base;
            } else if (auto field = std::get_if<FieldPlace>(&ctx[root.id])) {
                place.indices.push_back(ctx.field_position(*field));
                root.id = field->base;
            } else {
                break;
            }
        }
        return place;
    }

    Status push_path(const Place& place, Span span) {
        for (auto it = place.indices.rbegin(); it != place.indices.rend(); ++it) {
            if (auto position = std::get_if<std::size_t>(&*it))
                push_index(*position, span);
            else if (auto status = value(std::get<EntRef>(*it)); !status)
                return status;
        }
        return std::monostate{};
    }

    Status pointer_to(EntRef target) {
        auto place = place_path(target);
        if (auto deref = std::get_if<Dereference>(&ctx[place.root.id])) {
            if (auto status = value(deref->pointer); !status)
                return status;
            if (auto status = push_path(place, target.span); !status)
                return status;
            if (!place.indices.empty())
                routine.code.push_back({lir::OffsetAddress{place.indices.size()}, target.span});
            return std::monostate{};
        }
        if (auto status = push_path(place, target.span); !status)
            return status;
        bool writable = ctx.writable(target.id);
        bool is_static = ctx.region_of(place.root.id) && ctx.region_of(place.root.id)->is_static;
        std::size_t slot;
        if (is_static) {
            slot = static_slot(place.root.id);
        } else {
            auto local = locals.find(place.root.id);
            if (local == locals.end() || !local->second.initialized || local->second.components)
                return invalid(target.span, "address requires an initialized, directly stored region");
            slot = local->second.slot;
        }
        routine.code.push_back({lir::Address{slot, place.indices.size(), writable, is_static},
                                target.span});
        return std::monostate{};
    }

    Status project_update(const Update& op, Span span) {
        auto member = std::get_if<UnionMember>(&ctx[op.target.id]);
        auto target = member ? member->base : op.target;
        auto kind = ctx.value_type(op.target.id);

        // The pointer holds the resolved location while the right operand runs.
        if (auto status = pointer_to(target); !status)
            return status;
        auto address = routine.slots++;
        auto result = routine.slots++;
        routine.code.push_back({lir::StV{address}, span});
        routine.code.push_back({lir::LdV{address}, span});
        routine.code.push_back({lir::ReadPointer{}, span});
        if (member)
            routine.code.push_back({lir::UnionAccess{lir::UnionOp::read, kind}, span});
        if (op.old_value) {
            routine.code.push_back({lir::StV{result}, span});
            routine.code.push_back({lir::LdV{result}, span});
        }

        if (auto status = value(op.operand); !status)
            return status;
        routine.code.push_back({lir::BinOp{op.op, kind}, span});
        if (!op.old_value) {
            routine.code.push_back({lir::StV{result}, span});
            routine.code.push_back({lir::LdV{result}, span});
        }
        routine.code.push_back({lir::LdV{address}, span});
        if (member)
            routine.code.push_back({lir::UnionAccess{lir::UnionOp::write_pointer, kind}, span});
        else
            routine.code.push_back({lir::WritePointer{}, span});
        routine.code.push_back({lir::LdV{result}, span});
        return std::monostate{};
    }

    Status assign_union(EntRef target, const UnionMember& member) {
        if (!ctx.writable(target.id))
            return invalid(target.span, "cannot modify immutable union region");
        auto place = place_path(member.base);
        auto type = ctx.value_type(member.member);
        if (std::holds_alternative<Dereference>(ctx[place.root.id])) {
            if (auto status = pointer_to(member.base); !status)
                return status;
            routine.code.push_back({lir::UnionAccess{lir::UnionOp::write_pointer, type}, target.span});
            return std::monostate{};
        }
        if (auto status = push_path(place, target.span); !status)
            return status;
        if (auto status = read(place.root); !status)
            return status;
        routine.code.push_back({lir::UnionAccess{lir::UnionOp::write, type, place.indices.size()},
                                target.span});
        return write(place.root);
    }

    Status assign(const Assign& op, bool yields_value) {
        if (auto status = value(op.source); !status)
            return status;
        const bool unit = ctx.value_type(op.target.id) == ValueType::unit;
        std::optional<std::size_t> result;
        if (yields_value && !unit) {
            // Preserve this write's value across location evaluation and the store.
            result = routine.slots++;
            routine.code.push_back({lir::StV{*result}, op.source.span});
            routine.code.push_back({lir::LdV{*result}, op.source.span});
        }
        if (unit)
            routine.code.push_back({lir::Push{false}, op.source.span});
        if (auto status = assign_to(op); !status)
            return status;
        if (result) {
            routine.code.push_back({lir::LdV{*result}, op.target.span});
            routine.code.push_back({lir::CloseLocal{*result}, op.target.span});
        }
        return std::monostate{};
    }

    Status assign_to(const Assign& op) {
        if (auto member = std::get_if<UnionMember>(&ctx[op.target.id]))
            return assign_union(op.target, *member);
        auto place = place_path(op.target);
        if (std::holds_alternative<Dereference>(ctx[place.root.id])) {
            if (!ctx.writable(op.target.id))
                return invalid(op.target.span, "cannot modify immutable region");
            if (auto status = pointer_to(op.target); !status)
                return status;
            routine.code.push_back({lir::WritePointer{}, op.target.span});
            return std::monostate{};
        }
        if (place.indices.empty())
            return write(op.target, op.initializing);
        if (op.initializing || !ctx.writable(op.target.id))
            return invalid(op.target.span, "cannot modify immutable region");
        if (auto status = push_path(place, op.target.span); !status)
            return status;
        // An index expression can update the region. Read it after evaluating the indices.
        if (auto status = read(place.root); !status)
            return status;
        routine.code.push_back({lir::ArraySet{place.indices.size()}, op.target.span});
        return write(place.root);
    }

    Status statement(const Assign& op) {
        return assign(op, false);
    }

    Status statement(const Default& op) {
        auto local = locals.find(op.target.id);
        if (local == locals.end() || local->second.components)
            return invalid(op.target.span, "default requires a stored field");
        if (local->second.initialized)
            return std::monostate{};
        if (!local->second.possibly_initialized)
            return statement(Assign{op.target, op.source, true});

        routine.code.push_back({lir::Initialized{local->second.slot}, op.target.span});
        auto initialize = routine.code.size();
        routine.code.push_back({lir::JumpFalse{initialize + 2}, op.target.span});
        auto skip = routine.code.size();
        routine.code.push_back({lir::Jump{}, op.target.span});
        local->second.possibly_initialized = false;
        if (auto status = statement(Assign{op.target, op.source, true}); !status)
            return status;
        std::get<lir::Jump>(routine.code[skip].op).target = routine.code.size();
        return std::monostate{};
    }

    bool initialized(CompentRef id) const {
        const auto& local = locals.at(id);
        if (!local.components)
            return local.initialized;

        const auto& structure = std::get<Struct>(ctx[ctx.region_of(id)->type]);
        for (auto field : structure.fields)
            if (!initialized(*ctx.find_field_place(id, field)))
                return false;
        return true;
    }

    void forget_components(CompentRef id) {
        if (locals.at(id).components) {
            const auto& structure = std::get<Struct>(ctx[ctx.region_of(id)->type]);
            for (auto field : structure.fields)
                forget_components(*ctx.find_field_place(id, field));
        }
        locals.erase(id);
    }

    Status statement(const Finish& op) {
        auto instance = op.instance;
        // Packed storage is addressable. Keep separate slots for a partial declaration.
        if (!initialized(instance.id))
            return std::monostate{};
        if (auto status = read(instance); !status)
            return status;
        forget_components(instance.id);
        auto slot = local_slot();
        locals.emplace(instance.id, Local{slot, true, true});
        routine.code.push_back({lir::StV{slot}, instance.span});
        return std::monostate{};
    }

    Status statement(const DoStmt& op) {
        if (auto status = value(op.value); !status)
            return status;
        if (ctx.value_type(op.value.id) != ValueType::unit && completes(op.value))
            routine.code.push_back({lir::Drop{}, op.value.span});
        return std::monostate{};
    }

    Status body(const SemTree& scope, Span span, bool nested = false) {
        if (scope.done_target)
            begin_target(*scope.done_target, span);
        if (nested)
            block_slots.emplace_back();
        for (const auto& op : scope.statements) {
            auto status = std::visit([this](const auto& step) { return statement(step); }, op);
            if (!status)
                return status;
        }
        bool natural = true;
        if (scope.tail) {
            if (auto status = value(*scope.tail); !status)
                return status;
            natural = completes(*scope.tail);
        } else if (!scope.statements.empty()) {
            if (auto stmt = std::get_if<DoStmt>(&scope.statements.back()))
                natural = completes(stmt->value);
        }
        if (nested) {
            if (natural)
                close_blocks(block_slots.size() - 1, span);
            block_slots.pop_back();
        }
        if (scope.done_target)
            end_target(*scope.done_target, natural);
        return std::monostate{};
    }

    void emit_return(ValueType type, Span span) {
        routine.code.push_back({lir::Return{type}, span});
    }

    Status project_fn(EntRef ref) {
        const auto& fn = std::get<Fn>(ctx[ref.id]);
        if (fn.builtin == BuiltinFn::assert_) {
            module.fns.push_back({1, {{lir::LdV{0}, ref.span}, {lir::Assert{}, ref.span},
                                      {lir::Return{ValueType::unit}, ref.span}}, 1});
            return std::monostate{};
        }
        if (!fn.body)
            return invalid(ref.span, "cannot project an incomplete fn");
        const auto& signature = std::get<FnType>(ctx[fn.signature]);

        // The first slots are initialized by the call, in declaration order.
        locals.clear();
        routine            = {};
        routine.parameters = fn.parameters.size();
        for (auto parameter : fn.parameters) {
            auto slot = routine.slots++;
            locals.emplace(parameter, Local{slot, true, true});
        }
        const auto& environment = captures.at(ref.id);
        routine.captures = environment.size();
        for (auto region : environment)
            locals.emplace(region, Local{routine.slots++, true, true});
        if (fn.return_target)
            begin_target(*fn.return_target, fn.body->span);
        if (auto status = value(*fn.body); !status)
            return status;
        if (fn.return_target)
            end_target(*fn.return_target, false);
        if (completes(*fn.body))
            emit_return(ctx.value_type_of(signature.result), fn.body->span);
        module.fns.push_back(std::move(routine));
        return std::monostate{};
    }

public:
    Projection(const Compctx& ctx, const SemTree& entry, std::span<const FnExport> exports)
        : ctx(ctx), captures(find_captures(entry, ctx, exports)) {}

    Result<lir::Module> run(const SemTree& entry, Span end, std::span<const FnExport> exports) {
        if (auto status = body(entry, end); !status)
            return status.error();
        auto kind = ctx.value_type_of(entry.result);
        if (kind != ValueType::never)
            emit_return(kind, end);
        module.entry = std::move(routine);

        for (const auto& exported : exports) {
            const auto& fn = std::get<Fn>(ctx[exported.target.id]);
            const auto& signature = std::get<FnType>(ctx[fn.signature]);
            NativeExport link{exported.abi, exported.symbol, fn_index(exported.target),
                              {}, ctx.value_type_of(signature.result)};
            for (auto parameter : signature.parameters)
                link.parameters.push_back(ctx.value_type_of(parameter));
            module.native_exports.push_back(std::move(link));
        }

        // Each fn may append additional callees, including targets in recursive cycles.
        for (std::size_t i = 0; i < fns.size(); ++i) {
            if (auto status = project_fn(fns[i]); !status)
                return status.error();
        }
        return std::move(module);
    }
};
} // namespace

Result<lir::Module> project(const SemTree& entry, const Compctx& ctx, Span end,
                            std::span<const FnExport> exports) {
    return Projection(ctx, entry, exports).run(entry, end, exports);
}
} // namespace islang
