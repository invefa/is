#include "project.hpp"
#include "compiler/isvm/representation.hpp"
#include "compiler/semantic/captures.hpp"
#include "lifetimes.hpp"

namespace islang {
namespace {
Diag invalid(Span span, std::string message) {
    return {DiagId::invalid_operation, span, std::move(message)};
}

class Projection {
    const Compctx& ctx;
    const FnCaptures captures;
    const bool record_instructions;
    std::vector<Diag>* const warnings;
    std::set<std::pair<std::size_t, std::size_t>> warned_cycle_sites;
    std::map<const Default*, DefaultInit> defaults;
    lir::Module    module;
    lir::Fn        routine;
    std::size_t    next_block{};

    lir::BlockId reserve_block() {
        return lir::BlockId{next_block++};
    }

    void close_block(Span span) {
        if (!routine.blocks.empty() && !routine.blocks.back().terminator)
            routine.blocks.back().terminator = lir::Terminator{lir::Unreachable{}, span};
    }

    void start_block(lir::BlockId id, Span span) {
        close_block(span);
        routine.blocks.push_back({id, {}, {}});
    }

    lir::Block& open_block(Span span) {
        // Keep projecting source after a control transfer for diagnostics.
        if (routine.blocks.back().terminator)
            start_block(reserve_block(), span);
        return routine.blocks.back();
    }

    void emit(lir::Lir instruction) {
        auto& block = open_block(instruction.span);
        block.code.push_back(std::move(instruction));
    }

    void terminate(lir::Terminator terminator) {
        open_block(terminator.span).terminator = terminator;
    }

    // Calls refer to fn indices. Discover callees while projecting each routine.
    std::map<CompentRef, std::size_t> fn_indices;
    std::vector<EntRef>               fns;

    struct Local {
        std::size_t slot;
        bool        initialized;
        bool        possibly_initialized;
        bool        components{};
        std::vector<std::size_t> path{};
        std::optional<CompentRef> stored_fn{};
    };

    using Locals = std::map<CompentRef, Local>;
    Locals locals;
    std::vector<std::vector<std::size_t>> block_slots;
    std::vector<std::vector<EntRef>> deferred;

    Status run_deferred(std::size_t depth) {
        for (auto i = deferred.size(); i > depth; --i) {
            const auto actions = deferred[i - 1];
            for (auto action = actions.rbegin(); action != actions.rend(); ++action)
                if (auto status = statement(DoStmt{*action}); !status)
                    return status;
        }
        return std::monostate{};
    }

    void close_blocks(std::size_t depth, Span span) {
        for (auto i = block_slots.size(); i > depth; --i)
            for (auto slot : block_slots[i - 1])
                emit({lir::CloseLocal{slot}, span});
    }

    std::size_t local_slot() {
        auto slot = routine.slots++;
        routine.local_depths.emplace(slot, block_slots.size());
        if (!block_slots.empty())
            block_slots.back().push_back(slot);
        return slot;
    }

    struct ExitTarget {
        std::size_t              mark;
        std::size_t              depth;
        std::optional<lir::BlockId> repeat;
        std::optional<lir::BlockId> destination;
        std::optional<Locals>    incoming;
        std::optional<Locals>    backedges;
        std::size_t defer_depth{};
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
            if (it->second.stored_fn != other->second.stored_fn)
                it->second.stored_fn.reset();
            ++it;
        }
    }

    void begin_target(ExitId id, Span span) {
        auto mark = routine.slots++;
        emit({lir::MarkStack{mark}, span});
        exits.emplace(id, ExitTarget{mark, block_slots.size(), {}, {}, {}, {}, deferred.size()});
    }

    void end_target(ExitId id, bool normal_exit, Span span) {
        auto target = exits.extract(id);
        if (auto destination = target.mapped().destination) {
            if (normal_exit)
                terminate({lir::Jump{*destination}, span});
            start_block(*destination, span);
        }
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

        auto keep = isvm::value_representation(exit.value.id, ctx) != ValueType::unit;
        emit({lir::UnwindStack{target->second.mark, keep}, span});
        if (auto status = run_deferred(target->second.defer_depth); !status)
            return status;
        if (exit.kind != ExitKind::return_)
            close_blocks(target->second.depth, span);
        if (exit.kind == ExitKind::return_) {
            emit_return(isvm::value_representation(exit.value.id, ctx), span);
        } else if (exit.kind == ExitKind::continue_) {
            if (!target->second.repeat)
                return invalid(span, "continue requires a loop target");
            auto& backedges = target->second.backedges;
            if (backedges)
                merge_locals(*backedges, locals);
            else
                backedges = locals;
            terminate({lir::Jump{*target->second.repeat}, span});
        } else {
            auto& incoming = target->second.incoming;
            if (incoming)
                merge_locals(*incoming, locals);
            else
                incoming = locals;
            auto& destination = target->second.destination;
            if (!destination)
                destination = reserve_block();
            terminate({lir::Jump{*destination}, span});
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
            emit({lir::StStatic{static_slot(target.id)}, target.span});
            return std::monostate{};
        }

        auto it = locals.find(target.id);
        if (it == locals.end())
            return invalid(target.span, "assignment requires a local region");
        if (it->second.components) {
            const auto& structure = type_as<Struct>(ctx[ctx.region_of(target.id)->type]);
            auto temporary = routine.slots++;
            emit({lir::StV{temporary}, target.span});
            for (std::size_t i = 0; i < structure.fields.size(); ++i) {
                auto field = ctx.find_field_place(target.id, structure.fields[i]);
                emit({lir::LdV{temporary}, target.span});
                push_index(i, target.span);
                emit({lir::ArrayGet{}, target.span});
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
        const auto& storage = it->second;
        if (!storage.path.empty()) {
            push_storage_path(storage, target.span);
            emit({lir::LdV{storage.slot}, target.span});
            emit({lir::ArraySet{storage.path.size()}, target.span});
        }
        emit({lir::StV{storage.slot}, target.span});
        it->second.initialized = it->second.possibly_initialized = true;
        return std::monostate{};
    }

    void push_index(std::size_t position, Span span) {
        emit({lir::Push{Number{ValueType::usize, position}}, span});
    }

    void push_storage_path(const Local& storage, Span span) {
        for (auto position : storage.path)
            push_index(position, span);
    }

    lir::MakeProduct layout(const Tuple& tuple) const {
        lir::MakeProduct result;
        for (auto part : tuple.parts)
            result.parts.push_back(isvm::type_representation(part, ctx));
        return result;
    }

    lir::MakeProduct layout(const Struct& structure) const {
        lir::MakeProduct result;
        for (auto field : structure.fields)
            result.parts.push_back(isvm::value_representation(field, ctx));
        return result;
    }

    bool carries_address(CompentRef value) const {
        const auto type = ctx.type_of_value(value);
        return type && contains_pointer(*type, ctx);
    }

    Status read(EntRef region) {
        if (ctx.region_of(region.id)->is_static) {
            emit({lir::LdStatic{static_slot(region.id)}, region.span});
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
            emit({lir::ArrayGet{carries_address(region.id)}, region.span});
            return std::monostate{};
        }
        if (!initialized(region.id))
            return invalid(region.span, "read of uninitialized region");
        emit({lir::LdV{local->second.slot}, region.span});
        for (std::size_t i = 0; i < local->second.path.size(); ++i) {
            push_index(local->second.path[i], region.span);
            emit({lir::ArrayGet{i + 1 < local->second.path.size() || carries_address(region.id)}, region.span});
        }
        return std::monostate{};
    }

    Status conditional(const Conditional& branch) {
        if (auto status = value(branch.condition); !status)
            return status;

        auto entry = locals;
        const auto yes = reserve_block();
        const auto no = reserve_block();
        const bool then_reaches_join = completes(branch.consequent);
        const bool else_reaches_join = completes(branch.alternative);
        const auto join = then_reaches_join || else_reaches_join ? std::optional{reserve_block()}
                                                              : std::nullopt;
        terminate({lir::Branch{yes, no}, branch.condition.span});
        start_block(yes, branch.consequent.span);
        if (auto status = value(branch.consequent); !status)
            return status;
        auto consequent = std::move(locals);
        if (then_reaches_join)
            terminate({lir::Jump{*join}, branch.consequent.span});

        start_block(no, branch.alternative.span);
        locals = entry;
        if (auto status = value(branch.alternative); !status)
            return status;
        if (else_reaches_join)
            terminate({lir::Jump{*join}, branch.alternative.span});

        // A branch that transfers control contributes no state to this join.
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
            start_block(*join, branch.alternative.span);
        return std::monostate{};
    }

    Status while_expr(const While& loop, Span span) {
        auto entry = locals;

        if (loop.target)
            begin_target(*loop.target, span);
        const auto repeat = reserve_block();
        terminate({lir::Jump{repeat}, span});
        start_block(repeat, span);
        if (loop.target)
            exits.at(*loop.target).repeat = repeat;

        std::optional<lir::BlockId> condition_exit;
        if (loop.condition) {
            if (auto status = value(*loop.condition); !status)
                return status;
            const auto body = reserve_block();
            condition_exit = reserve_block();
            terminate({lir::Branch{body, *condition_exit}, loop.condition->span});
            start_block(body, loop.body.span);
        }
        auto after_condition = locals;

        if (auto status = statement(DoStmt{loop.body}); !status)
            return status;
        std::optional<Locals> backedges;
        if (loop.target)
            backedges = std::move(exits.at(*loop.target).backedges);
        if (completes(loop.body)) {
            terminate({lir::Jump{repeat}, loop.body.span});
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
            start_block(*condition_exit, loop.alternative.span);
            if (auto status = value(loop.alternative); !status)
                return status;
        }
        if (loop.target)
            end_target(*loop.target, condition_exit && completes(loop.alternative), span);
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
            if (local->second.components || !local->second.initialized || !local->second.path.empty())
                return invalid(operand.span, "capture requires an initialized, directly stored region");
            closure.captures.push_back(local->second.slot);
        }
        emit({std::move(closure), operand.span});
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
        const auto& type = type_as<FnType>(ctx[*ctx.type_of_value(invocation.callee.id)]);
        std::optional<std::size_t> known;
        if (auto function = known_fn(invocation.callee.id))
            known = fn_index({*function, invocation.callee.span});
        lir::Op op = direct ? lir::Op{lir::FnCall{*known}} :
            lir::Op{lir::IndirectCall{invocation.arguments.size(), known,
                                     isvm::type_representation(type.result, ctx),
                                     contains_pointer(type.result, ctx)}};
        emit({op, span});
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
            return pointer_to(address->place, place_path(address->place), address->writable);
        if (auto match = std::get_if<Match>(&expr))
            return body(match->program, span, true);
        if (auto component = std::get_if<EnumComponent>(&expr)) {
            pending.emplace_back(lir::Lir{lir::ArrayGet{!component->tag}, span});
            pending.emplace_back(lir::Lir{
                lir::Push{Number{ValueType::usize, component->tag ? 0u : 1u}}, span});
            pending.emplace_back(component->subject);
            return std::monostate{};
        }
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
                lir::Compare{comparison->relation, isvm::value_representation(comparison->lhs.id, ctx)}, span});
            pending.emplace_back(comparison->rhs);
            pending.emplace_back(comparison->lhs);
        } else if (auto stride = std::get_if<SpanStride>(&expr)) {
            const auto type = isvm::value_representation(stride->high.id, ctx);
            pending.emplace_back(lir::Lir{lir::SpanStride{type}, span});
            pending.emplace_back(lir::Lir{lir::Push{Number{ValueType::u64, stride->stride}}, span});
            pending.emplace_back(stride->low);
            pending.emplace_back(stride->high);
        } else if (auto binary = std::get_if<BinaryExpr>(&expr)) {
            pending.emplace_back(
                lir::Lir{lir::BinOp{binary->op, isvm::value_representation(binary->lhs.id, ctx)}, binary->location});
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
                emit(*instruction);
                continue;
            }
            auto        operand = std::get<EntRef>(next);
            const auto& compent = ctx[operand.id];
            if (auto literal = std::get_if<Literal>(&compent)) {
                emit({lir::Push{literal->value}, operand.span});
            } else if (std::holds_alternative<Fn>(compent)) {
                if (auto status = fn_value(operand); !status)
                    return status;
            } else if (auto init = std::get_if<ArrayInit>(&compent)) {
                if (init->program) {
                    if (auto status = body(*init->program, operand.span, true); !status)
                        return status;
                    continue;
                }
                auto element = type_as<Array>(ctx[init->type]).element;
                pending.emplace_back(lir::Lir{
                    lir::MakeArray{isvm::type_representation(element, ctx), init->elements.size()}, operand.span});
                for (auto it = init->elements.rbegin(); it != init->elements.rend(); ++it)
                    pending.emplace_back(*it);
            } else if (auto init = std::get_if<UnionInit>(&compent)) {
                auto type = init->initial ? isvm::value_representation(init->initial->id, ctx) : ValueType::unavailable;
                pending.emplace_back(lir::Lir{lir::UnionAccess{lir::UnionOp::make, type}, operand.span});
                if (init->initial)
                    pending.emplace_back(*init->initial);
            } else if (auto member = std::get_if<UnionMember>(&compent)) {
                auto type = isvm::value_representation(member->member, ctx);
                pending.emplace_back(lir::Lir{lir::UnionAccess{lir::UnionOp::read, type}, operand.span});
                pending.emplace_back(member->base);
            } else if (auto init = std::get_if<EnumInit>(&compent)) {
                const auto& variant = std::get<EnumVariant>(ctx[init->variant]);
                lir::MakeProduct layout{{ValueType::usize}};
                if (init->payload && variant.payload != Compctx::unit)
                    layout.parts.push_back(isvm::type_representation(variant.payload, ctx));
                pending.emplace_back(lir::Lir{std::move(layout), operand.span});
                if (init->payload)
                    pending.emplace_back(*init->payload);
                push_index(variant.index, operand.span);
            } else if (auto tuple = std::get_if<TupleInit>(&compent)) {
                pending.emplace_back(lir::Lir{layout(type_as<Tuple>(ctx[tuple->type])), operand.span});
                for (auto it = tuple->parts.rbegin(); it != tuple->parts.rend(); ++it) {
                    if (isvm::value_representation(it->id, ctx) == ValueType::unit)
                        pending.emplace_back(lir::Lir{lir::Push{false}, it->span});
                    pending.emplace_back(*it);
                }
            } else if (auto init = std::get_if<InstanceInit>(&compent)) {
                if (auto status = body(init->program, operand.span, true); !status)
                    return status;
            } else if (auto init = std::get_if<StructInit>(&compent)) {
                const auto& structure = type_as<Struct>(ctx[init->type]);
                pending.emplace_back(lir::Lir{layout(structure), operand.span});
                for (auto i = structure.fields.size(); i > 0; --i) {
                    auto position = i - 1;
                    auto initial = ctx.field_initializer(structure.fields[position], init->arguments,
                                                         position, operand.span);
                    if (!initial)
                        return invalid(operand.span, "struct value requires every field to be initialized");
                    pending.emplace_back(*initial);
                }
            } else if (auto index = std::get_if<ArrayIndex>(&compent)) {
                if (index->type == Compctx::unit)
                    pending.emplace_back(lir::Lir{lir::Drop{}, operand.span});
                pending.emplace_back(lir::Lir{lir::ArrayGet{carries_address(operand.id)}, index->index.span});
                pending.emplace_back(index->index);
                pending.emplace_back(index->base);
            } else if (auto place = std::get_if<Dereference>(&compent)) {
                pending.emplace_back(lir::Lir{lir::ReadPointer{carries_address(operand.id)}, operand.span});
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
            } else if (!has_type<Unit>(compent)) {
                return invalid(operand.span, "expected runtime value");
            }
        }
        return std::monostate{};
    }

    void reserve_product(const Struct& structure, Span span) {
        for (auto field : structure.fields) {
            auto type = ctx.region_of(field)->type;
            if (auto inner = type_if<Struct>(&ctx[type]))
                reserve_product(*inner, span);
            else
                emit({lir::Uninitialized{}, span});
        }
        emit({layout(structure), span});
    }

    Status statement(const Declare& op) {
        const auto& region = *ctx.region_of(op.region.id);
        if (!is_stored_value(isvm::type_representation(region.type, ctx)))
            return invalid(op.region.span, "local type has no runtime storage");
        Local storage{0, false, false, op.components};
        const auto* field = std::get_if<FieldPlace>(&ctx[op.region.id]);
        const auto parent = field ? locals.find(field->base) : locals.end();
        if (parent != locals.end() && parent->second.components) {
            storage.slot = parent->second.slot;
            storage.path = parent->second.path;
            storage.path.push_back(ctx.field_position(*field));
        } else {
            storage.slot = local_slot();
            if (op.components) {
                reserve_product(type_as<Struct>(ctx[region.type]), op.region.span);
                emit({lir::StV{storage.slot}, op.region.span});
            }
        }
        locals.insert_or_assign(op.region.id, std::move(storage));
        if (!op.initial)
            return std::monostate{};
        auto status = statement(Assign{op.region, *op.initial});
        if (status && std::holds_alternative<Region>(ctx[op.region.id]) &&
            !ctx.writable(op.region.id))
            locals.at(op.region.id).stored_fn = known_fn(op.initial->id);
        return status;
    }

    struct Place {
        EntRef root;
        std::vector<PlaceIndex> indices;
        std::optional<ValueType> union_member{};
    };

    Place place_path(EntRef target) const {
        Place place{target, {}};
        auto& root = place.root;
        if (const auto* member = std::get_if<UnionMember>(&ctx[root.id])) {
            place.union_member = isvm::value_representation(member->member, ctx);
            root = member->base;
        }
        while (!locals.contains(root.id)) {
            auto projection = ctx.place_projection(root);
            if (!projection)
                break;
            place.indices.push_back(projection->index);
            root = projection->base;
        }
        return place;
    }

    Status push_path(const Place& place, Span span) {
        for (auto it = place.indices.rbegin(); it != place.indices.rend(); ++it) {
            if (it->field_position)
                push_index(*it->field_position, span);
            else if (auto status = value(it->source); !status)
                return status;
        }
        return std::monostate{};
    }

    Status pointer_to(EntRef target, const Place& place, bool writable = true) {
        if (auto status = address_root(target, place, writable); !status)
            return status;
        if (place.union_member)
            emit({lir::UnionAccess{lir::UnionOp::address, *place.union_member}, target.span});
        return std::monostate{};
    }

    Status address_root(EntRef target, const Place& place, bool writable) {
        if (auto deref = std::get_if<Dereference>(&ctx[place.root.id])) {
            if (auto status = value(deref->pointer); !status)
                return status;
            if (auto status = push_path(place, target.span); !status)
                return status;
            if (!place.indices.empty())
                emit({lir::OffsetAddress{place.indices.size()}, target.span});
            if (!writable)
                emit({lir::ReadOnlyAddress{}, target.span});
            return std::monostate{};
        }
        writable = writable && ctx.writable(target.id);
        bool is_static = ctx.region_of(place.root.id) && ctx.region_of(place.root.id)->is_static;
        std::size_t slot;
        std::size_t depth = place.indices.size();
        if (is_static) {
            slot = static_slot(place.root.id);
        } else {
            auto local = locals.find(place.root.id);
            if (local == locals.end())
                return invalid(target.span, "place has no storage in this frame");
            slot = local->second.slot;
            depth += local->second.path.size();
            push_storage_path(local->second, target.span);
        }
        if (auto status = push_path(place, target.span); !status)
            return status;
        // Index evaluation can initialize the base. Check at the point where
        // the pointer is formed, and use the tracked field when constructing.
        if (!is_static && !initialized(place.root.id))
            return invalid(target.span, "taking an address requires an initialized place");
        emit({lir::Address{slot, depth, writable, is_static}, target.span});
        return std::monostate{};
    }

    Status project_update(const Update& op, Span span) {
        auto kind = isvm::value_representation(op.target.id, ctx);

        // The pointer holds the resolved location while the right operand runs.
        auto place = place_path(op.target);
        if (locals.contains(place.root.id) && !initialized(place.root.id))
            return invalid(op.target.span, "read of uninitialized region");
        if (auto status = pointer_to(op.target, place); !status)
            return status;
        auto address = routine.slots++;
        auto result = routine.slots++;
        emit({lir::StV{address}, span});
        emit({lir::LdV{address}, span});
        emit({lir::ReadPointer{}, span});
        if (op.old_value) {
            emit({lir::StV{result}, span});
            emit({lir::LdV{result}, span});
        }

        if (auto status = value(op.operand); !status)
            return status;
        emit({lir::BinOp{op.op, kind}, span});
        if (!op.old_value) {
            emit({lir::StV{result}, span});
            emit({lir::LdV{result}, span});
        }
        emit({lir::LdV{address}, span});
        emit({lir::WritePointer{}, span});
        emit({lir::LdV{result}, span});
        return std::monostate{};
    }

    Status assign_union(EntRef target, const Place& place) {
        if (!ctx.writable(target.id))
            return invalid(target.span, "cannot modify immutable union region");
        if (std::holds_alternative<Dereference>(ctx[place.root.id])) {
            if (auto status = pointer_to(target, place); !status)
                return status;
            emit({lir::WritePointer{}, target.span});
            return std::monostate{};
        }
        if (auto status = push_path(place, target.span); !status)
            return status;
        if (auto status = read(place.root); !status)
            return status;
        emit({lir::UnionAccess{lir::UnionOp::write, *place.union_member, place.indices.size()},
                                target.span});
        return write(place.root);
    }

    std::optional<CompentRef> known_fn(CompentRef value) const {
        if (std::holds_alternative<Fn>(ctx[value]))
            return value;
        if (const auto* expression = std::get_if<Expr>(&ctx[value])) {
            if (const auto* read = std::get_if<Read>(&expression->as))
                value = read->region;
        }
        auto local = locals.find(value);
        return local == locals.end() ? std::nullopt : local->second.stored_fn;
    }

    void warn_capture_cycle(const Assign& assignment) {
        if (!warnings || !std::holds_alternative<Region>(ctx[assignment.target.id]))
            return;
        auto fn = known_fn(assignment.source.id);
        if (!fn || !captures.at(*fn).contains(assignment.target.id))
            return;
        if (warned_cycle_sites.emplace(assignment.target.span.begin, assignment.source.span.end).second)
            warnings->push_back({DiagId::closure_capture_cycle, assignment.target.span,
                "storing this closure in a region it captures creates a reference cycle",
                Severity::warning,
                {{assignment.source.span, "use _ for self-recursion, or replace the stored callback when unregistering"}}});
    }

    Status assign(const Assign& op, bool yields_value) {
        if (auto status = value(op.source); !status)
            return status;
        const bool unit = isvm::value_representation(op.target.id, ctx) == ValueType::unit;
        std::optional<std::size_t> result;
        if (yields_value && !unit) {
            // Preserve this write's value across location evaluation and the store.
            result = routine.slots++;
            emit({lir::StV{*result}, op.source.span});
            emit({lir::LdV{*result}, op.source.span});
        }
        if (unit)
            emit({lir::Push{false}, op.source.span});
        if (auto status = assign_to(op); !status)
            return status;
        warn_capture_cycle(op);
        if (result) {
            emit({lir::LdV{*result}, op.target.span});
            emit({lir::CloseLocal{*result}, op.target.span});
        }
        return std::monostate{};
    }

    Status assign_to(const Assign& op) {
        auto place = place_path(op.target);
        if (place.union_member)
            return assign_union(op.target, place);
        if (std::holds_alternative<Dereference>(ctx[place.root.id])) {
            if (!ctx.writable(op.target.id))
                return invalid(op.target.span, "cannot modify immutable region through pointer");
            if (auto status = pointer_to(op.target, place); !status)
                return status;
            emit({lir::WritePointer{}, op.target.span});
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
        emit({lir::ArraySet{place.indices.size()}, op.target.span});
        return write(place.root);
    }

    Status statement(const Assign& op) {
        return assign(op, false);
    }

    Status statement(const Default& op) {
        auto local = locals.find(op.target.id);
        if (local == locals.end() || local->second.components)
            return invalid(op.target.span, "default requires a stored field");
        const auto mode = local->second.initialized ? DefaultInit::skip :
            local->second.possibly_initialized ? DefaultInit::conditional : DefaultInit::initialize;
        if (!record_instructions) {
            auto [site, inserted] = defaults.try_emplace(&op, mode);
            if (!inserted && site->second != mode)
                site->second = DefaultInit::conditional;
        }
        if (mode == DefaultInit::skip)
            return std::monostate{};
        if (mode == DefaultInit::initialize)
            return statement(Assign{op.target, op.source, true});

        auto bypass = locals;
        bypass.at(op.target.id).initialized = true;
        push_storage_path(local->second, op.target.span);
        emit({lir::Initialized{local->second.slot, local->second.path.size()}, op.target.span});
        const auto initialize = reserve_block();
        const auto join = reserve_block();
        terminate({lir::Branch{join, initialize}, op.target.span});
        start_block(initialize, op.target.span);
        local->second.possibly_initialized = false;
        if (auto status = statement(Assign{op.target, op.source, true}); !status)
            return status;
        if (completes(op.source)) {
            terminate({lir::Jump{join}, op.target.span});
            merge_locals(bypass, locals);
        }
        locals = std::move(bypass);
        start_block(join, op.target.span);
        return std::monostate{};
    }

    bool initialized(CompentRef id) const {
        auto entry = locals.find(id);
        if (entry == locals.end())
            return false;
        const auto& local = entry->second;
        if (!local.components)
            return local.initialized;

        const auto& structure = type_as<Struct>(ctx[ctx.region_of(id)->type]);
        for (auto field : structure.fields)
            if (!initialized(*ctx.find_field_place(id, field)))
                return false;
        return true;
    }

    void forget_components(CompentRef id) {
        if (locals.at(id).components) {
            const auto& structure = type_as<Struct>(ctx[ctx.region_of(id)->type]);
            for (auto field : structure.fields)
                forget_components(*ctx.find_field_place(id, field));
        }
        locals.erase(id);
    }

    Status statement(const Finish& op) {
        auto instance = op.instance;
        // Keep the same storage root so addresses taken during construction stay valid.
        if (!initialized(instance.id))
            return std::monostate{};
        auto storage = locals.at(instance.id);
        forget_components(instance.id);
        storage.components = false;
        storage.initialized = storage.possibly_initialized = true;
        locals.emplace(instance.id, std::move(storage));
        return std::monostate{};
    }

    Status statement(const Defer& op) {
        deferred.back().push_back(op.value);
        return std::monostate{};
    }

    Status statement(const DoStmt& op) {
        if (auto status = value(op.value); !status)
            return status;
        if (isvm::value_representation(op.value.id, ctx) != ValueType::unit && completes(op.value))
            emit({lir::Drop{}, op.value.span});
        return std::monostate{};
    }

    Status body(const SemTree& scope, Span span, bool nested = false) {
        if (scope.done_target)
            begin_target(*scope.done_target, span);
        if (nested)
            block_slots.emplace_back();
        deferred.emplace_back();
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
        if (natural)
            if (auto status = run_deferred(deferred.size() - 1); !status)
                return status;
        deferred.pop_back();
        if (nested) {
            if (natural)
                close_blocks(block_slots.size() - 1, span);
            block_slots.pop_back();
        }
        if (scope.done_target)
            end_target(*scope.done_target, natural, span);
        return std::monostate{};
    }

    void emit_return(ValueType type, Span span) {
        terminate({lir::Return{type}, span});
    }

    Status project_fn(EntRef ref) {
        const auto& fn = std::get<Fn>(ctx[ref.id]);
        if (fn.builtin == BuiltinFn::assert_) {
            module.fns.push_back({1, {{lir::BlockId{0},
                                      {{lir::LdV{0}, ref.span}, {lir::Assert{}, ref.span}},
                                      lir::Terminator{lir::Return{ValueType::unit}, ref.span}}}, 1});
            return std::monostate{};
        }
        if (!fn.body)
            return invalid(ref.span, "cannot project an incomplete fn");
        const auto& signature = type_as<FnType>(ctx[fn.signature]);

        // The first slots are initialized by the call, in declaration order.
        locals.clear();
        routine            = {};
        next_block         = 0;
        start_block(reserve_block(), fn.body->span);
        routine.parameters = fn.parameters.size();
        routine.result = isvm::type_representation(signature.result, ctx);
        for (auto parameter : fn.parameters) {
            auto slot = routine.slots++;
            routine.local_depths.emplace(slot, 0);
            routine.address_parameters.push_back(carries_address(parameter));
            locals.emplace(parameter, Local{slot, true, true});
        }
        const auto& captured_regions = captures.at(ref.id);
        routine.captures = captured_regions.size();
        for (auto region : captured_regions) {
            if (carries_address(region))
                return invalid(ref.span, "closure cannot capture a region containing ordinary pointers");
            locals.emplace(region, Local{routine.slots++, true, true});
        }
        if (fn.return_target)
            begin_target(*fn.return_target, fn.body->span);
        if (auto status = value(*fn.body); !status)
            return status;
        if (fn.return_target)
            end_target(*fn.return_target, false, fn.body->span);
        if (completes(*fn.body))
            emit_return(isvm::type_representation(signature.result, ctx), fn.body->span);
        close_block(fn.body->span);
        module.fns.push_back(std::move(routine));
        return std::monostate{};
    }

public:
    Projection(const Compctx& ctx, const SemTree& entry, std::span<const FnExport> exports, bool record,
               std::vector<Diag>* warnings)
        : ctx(ctx), captures(find_captures(entry, ctx, exports)), record_instructions(record), warnings(warnings) {}

    lir::Module take_module() { return std::move(module); }

    CheckedProjection take_check() {
        std::vector<CompentRef> order;
        order.reserve(fns.size());
        for (auto function : fns)
            order.push_back(function.id);
        return {std::move(order), std::move(defaults)};
    }

    Status run(const SemTree& entry, Span end, std::span<const FnExport> exports) {
        start_block(reserve_block(), end);
        if (auto status = body(entry, end); !status)
            return status.error();
        auto kind = isvm::type_representation(entry.result, ctx);
        routine.result = kind;
        if (kind != ValueType::never)
            emit_return(kind, end);
        close_block(end);
        module.entry = std::move(routine);

        for (const auto& exported : exports) {
            if (!record_instructions) {
                fn_index(exported.target);
                continue;
            }
            const auto& fn = std::get<Fn>(ctx[exported.target.id]);
            const auto& signature = type_as<FnType>(ctx[fn.signature]);
            NativeExport link{exported.abi, exported.symbol, fn_index(exported.target),
                              {}, isvm::type_representation(signature.result, ctx)};
            for (auto parameter : signature.parameters)
                link.parameters.push_back(isvm::type_representation(parameter, ctx));
            module.native_exports.push_back(std::move(link));
        }

        // Each fn may append additional callees, including targets in recursive cycles.
        for (std::size_t i = 0; i < fns.size(); ++i) {
            if (auto status = project_fn(fns[i]); !status)
                return status.error();
        }
        return check_lifetimes(module);
    }
};
} // namespace

Result<lir::Module> project(const SemTree& entry, const Compctx& ctx, Span end,
                            std::span<const FnExport> exports, std::vector<Diag>* warnings) {
    Projection projection(ctx, entry, exports, true, warnings);
    if (auto status = projection.run(entry, end, exports); !status)
        return status.error();
    return projection.take_module();
}

Result<CheckedProjection> check_projection(const SemTree& entry, const Compctx& ctx, Span end,
                                                  std::span<const FnExport> exports, std::vector<Diag>* warnings) {
    Projection projection(ctx, entry, exports, false, warnings);
    if (auto status = projection.run(entry, end, exports); !status)
        return status.error();
    return projection.take_check();
}
} // namespace islang
