#include "emitter.hpp"

#include <algorithm>
#include <ranges>

namespace islang::native_c {
namespace {
Diag invalid(Span span, std::string message) {
    return {DiagId::invalid_operation, span, std::move(message)};
}

std::string address(std::string_view value) { return "&(" + std::string(value) + ")"; }
} // namespace

Function::Function(Program& program) : program(program), ctx(program.ctx), types(program.types) {
    enter();
}

std::string Function::fresh(std::string_view hint, std::string_view binding) {
    return numbered("isc_" + std::string(hint), serial++, binding);
}

void Function::line(std::string_view text) {
    body.push_back({Line::text, std::string(text)});
}

void Function::label(std::string_view name) {
    body.push_back({Line::label, std::string(name) + ": ;"});
}

void Function::open_block(std::string code, bool required) {
    blocks.push_back({body.size(), required});
    body.push_back({Line::open, std::move(code)});
}

void Function::next_block(std::string code) {
    // An else arm replaces the preceding mandatory C block at the same depth.
    body.push_back({Line::next, std::move(code)});
}

void Function::close_block() {
    const auto block = blocks.back();
    blocks.pop_back();
    if (block.required)
        body.push_back({Line::close, "}"});
    else
        body[block.opening].kind = Line::omitted;
}

void Function::enter() { scopes.emplace_back(); }

void Function::cleanup(std::size_t depth) {
    for (auto i = scopes.size(); i > depth && !cleanup_error; --i) {
        const auto actions = scopes[i - 1].cleanup;
        for (auto step = actions.rbegin(); step != actions.rend(); ++step) {
            if (!step->deferred) {
                line(step->code);
                continue;
            }
            auto result = statement(DoStmt{*step->deferred});
            if (!result) {
                cleanup_error = result.error();
                return;
            }
        }
    }
}

void Function::leave(bool normal) {
    if (normal)
        cleanup(scopes.size() - 1);
    for (auto it = scopes.back().replaced.rbegin(); it != scopes.back().replaced.rend(); ++it) {
        if (it->second)
            locals.insert_or_assign(it->first, std::move(*it->second));
        else
            locals.erase(it->first);
    }
    scopes.pop_back();
}

void Function::remember(CompentRef id, Local local) {
    auto previous = locals.find(id);
    scopes.back().replaced.emplace_back(id, previous == locals.end() ? std::nullopt
                                                                   : std::optional{previous->second});
    locals.insert_or_assign(id, std::move(local));
}

std::string Function::variable(std::string_view type, std::string_view hint, std::string_view initial,
                               std::string_view binding) {
    if (!blocks.empty())
        blocks.back().required = true;
    auto name = fresh(hint, binding);
    auto declaration = std::string(type) + ' ' + name;
    if (!initial.empty())
        declaration += " = " + std::string(initial);
    line(declaration + ";");
    return name;
}

void Function::track(const Value& value, bool temporary) {
    if (value.owned) {
        const auto release = types.ownership_name(value.type, Ownership::release);
        scopes.back().cleanup.push_back({release + "(" + value.text + ");",
                                         temporary ? value.text : std::string{}});
    }
}

Value Function::temporary(CompentRef type, std::string_view hint, bool clean) {
    if (type == Compctx::unit)
        return {};
    if (type == Compctx::never_type)
        return never;
    const auto managed = types.managed(type);
    Value result{type, variable(types.type(type), hint, managed ? "{0}" : ""), managed};
    if (clean)
        track(result, true);
    return result;
}

Value Function::computed(CompentRef type, std::string expression, Use use, bool borrowed,
                         Precedence precedence) {
    if (type == Compctx::unit || type == Compctx::never_type) {
        line(expression + ";");
        return type == Compctx::unit ? Value{} : never;
    }
    const auto managed = types.managed(type);
    if (use == Use::initializer || (use == Use::immediate && !managed))
        return {type, std::move(expression), false, true, {}, managed && !borrowed, precedence};
    Value value{type, variable(types.type(type), "value", expression), managed};
    if (borrowed && value.owned)
        line(types.ownership_name(type, Ownership::retain) + "(" + value.text + ");");
    track(value, true);
    return value;
}

void Function::clear(Value value) {
    if (!value.owned)
        return;
    auto& pending = scopes.back().cleanup;
    const auto step = std::ranges::find(pending | std::views::reverse, value.text,
                                       &ScopeFrame::Cleanup::temporary);
    // Earlier exits already have their cleanup emitted; this only changes code
    // generated after consumption on the current path. Outer frames may be shared.
    if (step != (pending | std::views::reverse).end())
        pending.erase(std::prev(step.base()));
    else
        line(value.text + " = (" + types.name(value.type) + "){0};");
}

void Function::discard(Value value) {
    if (value.owned) {
        line(types.ownership_name(value.type, Ownership::release) + "(" + value.text + ");");
        clear(value);
    } else if (value.deferred) {
        line("(void)" + value.at_least(Precedence::unary) + ";");
    }
}

void Function::move(const Place& destination, Value value) {
    if (destination.type == Compctx::unit) {
        discard(value);
        return;
    }
    if (types.managed(destination.type)) {
        if (!value.owned)
            line(types.ownership_name(value.type, Ownership::retain) + "(" + value.text + ");");
        line(types.ownership_name(destination.type, Ownership::release) + "(" + destination.text + ");");
    }
    line(destination.text + " = " + value.text + ";");
    clear(value);
}

void Function::move(const Value& destination, Value value) {
    move(Place{destination.type, destination.text}, std::move(value));
}

void Function::assign_value(const Place& destination, Value value) {
    if (!destination.union_size.empty()) {
        program.runtime.require(Support::union_write);
        auto stored = computed(destination.type, value.text);
        line("isc_union_write(" + address(destination.text) + ", &" + stored.text +
             ", sizeof " + stored.text + ", " + destination.union_size + ");");
        return;
    }
    move(destination, std::move(value));
}

std::string Function::unsigned_offset(EntRef ref, const Value& value) const {
    auto integer = ctx.integer_value(ref.id);
    if (!integer) {
        const auto* region = std::get_if<Region>(&ctx[read_source(ref).id]);
        if (region && region->access == RegionAccess::immutable && region->initial)
            integer = ctx.integer_value(region->initial->id);
    }
    if (integer)
        return "UINT64_C(" + std::to_string(static_cast<std::uint64_t>(*integer)) + ")";
    const auto kind = ctx.basetype_kind(types.underlying(value.type));
    if (kind == ValueType::usize || kind == ValueType::u64)
        return value.at_least(Precedence::unary);
    return "(uint64_t)" + value.at_least(Precedence::unary);
}

Result<std::string> Function::index_access(CompentRef type, std::string_view base, EntRef index,
                                           bool bounds_proven) {
    type = types.underlying(type);
    if (has_type<Tuple>(ctx[type]) || has_type<Struct>(ctx[type])) {
        auto position = ctx.integer_value(index.id);
        if (!position || *position < 0)
            return invalid(index.span, "product requires a fixed component index");
        return std::string(base) + "." + types.field(type, static_cast<std::size_t>(*position));
    }
    auto offset = value(index, Use::immediate);
    if (!offset)
        return offset.error();
    if (!offset->reaches())
        return std::string{};
    auto result = std::string(base);
    if (bounds_proven)
        return result + ".data[" + offset->text + "]";
    const auto* array = type_if<Array>(&ctx[type]);
    const auto extent = array ? number(static_cast<std::size_t>(array->extent)) : result + ".length";
    if (array) {
        auto constant = ctx.integer_value(index.id);
        if (constant && *constant >= 0 && static_cast<std::uint64_t>(*constant) < array->extent)
            return result + ".data[" + number(static_cast<std::size_t>(*constant)) + "]";
    }
    // Evaluate the index at the point where the location is selected.
    program.runtime.require(Support::index);
    auto checked = variable("uint64_t", "index", "isc_index(" +
        unsigned_offset(index, *offset) + ", " + extent + ")");
    return result + ".data[" + checked + "]";
}

Result<Place> Function::place(EntRef ref) {
    if (auto local = locals.find(ref.id); local != locals.end())
        return local->second.place;
    if (const auto* region = ctx.region_of(ref.id); region && region->is_static) {
        const auto id = std::holds_alternative<FieldPlace>(ctx[ref.id])
            ? std::get<FieldPlace>(ctx[ref.id]).field : ref.id;
        return Place{region->type, program.global(id)};
    }
    const auto& compent = ctx[ref.id];
    if (const auto* field = std::get_if<FieldPlace>(&compent)) {
        auto base = place({field->base, ref.span});
        if (!base || base->type == Compctx::never_type)
            return base;
        auto projected = *base;
        const auto member = types.field(base->type, ctx.field_position(*field));
        projected.text = base->text + "." + member;
        projected.type = ctx.region_of(ref.id)->type;
        projected.union_size.clear();
        return projected;
    }
    if (const auto* subscript = std::get_if<ArrayIndex>(&compent)) {
        auto base = place(subscript->base);
        if (!base || base->type == Compctx::never_type)
            return base;
        auto projected = *base;
        auto selection = index_access(base->type, base->text, subscript->index, subscript->bounds_proven);
        if (!selection)
            return selection.error();
        if (selection->empty())
            return Place{Compctx::never_type, {}};
        projected.text = *selection;
        projected.type = subscript->type;
        projected.union_size.clear();
        return projected;
    }
    if (const auto* member = std::get_if<UnionMember>(&compent)) {
        auto base = place(member->base);
        if (!base || base->type == Compctx::never_type)
            return base;
        auto projected = *base;
        const auto& storage = type_as<Union>(ctx[types.underlying(base->type)]);
        const auto index = std::ranges::find(storage.regions, member->member) - storage.regions.begin();
        projected.union_size = address(base->text + ".initialized");
        projected.text = base->text + ".data." + types.field(base->type, index);
        projected.type = ctx.region_of(member->member)->type;
        return projected;
    }
    if (const auto* indirect = std::get_if<Dereference>(&compent)) {
        auto pointer = value(indirect->pointer);
        if (!pointer)
            return pointer.error();
        if (!pointer->reaches())
            return Place{Compctx::never_type, {}};
        return Place{indirect->type, "(*" + pointer->at_least(Precedence::unary) + ")", "NULL", {}, true};
    }
    return invalid(ref.span, "place has no storage in this function");
}

Result<Value> Function::union_read(const Place& place) {
    program.runtime.require(place.type == Compctx::bool_type ? Support::union_bool : Support::union_read);
    auto result = temporary(place.type, "member");
    const auto read = "isc_union_read(&" + result.text + ", " + address(place.text) +
        ", sizeof " + result.text + ", " + place.union_size + ");";
    if (place.type == Compctx::bool_type)
        line(result.text + " = isc_union_bool(" + address(place.text) + ", " + place.union_size + ");");
    else
        line(read);
    return result;
}

Result<Value> Function::read(Place place, Span, Use use) {
    if (place.type == Compctx::never_type)
        return never;
    if (place.type == Compctx::unit)
        return Value{};
    return !place.union_size.empty()
        ? union_read(place) : Result<Value>{computed(place.type, std::move(place.text), use, true)};
}

Result<Value> Function::subscript(const ArrayIndex& index, Span span, Use use) {
    const auto base_ref = read_source(index.base);
    const bool inline_offset = fixed_subscript(index);
    if ((simple_value(index.index.id) || inline_offset) && ctx.place_of(base_ref.id)) {
        auto base = place(base_ref);
        if (!base)
            return base.error();
        if (base->type == Compctx::never_type)
            return never;
        auto selection = index_access(base->type, base->text, index.index, index.bounds_proven);
        if (!selection)
            return selection.error();
        if (selection->empty())
            return never;
        return read({index.type, *selection, base->owner, {}, base->indirect}, span, use);
    }
    const bool borrow_base = inline_offset && simple_value(base_ref.id);
    auto base = value(index.base, borrow_base ? Use::initializer : Use::stored);
    if (!base || !base->reaches())
        return base;
    auto selection = index_access(base->type, base->at_least(Precedence::postfix), index.index, index.bounds_proven);
    if (!selection)
        return selection.error();
    if (selection->empty())
        return never;
    auto result = read({index.type, *selection}, span, base->owned ? Use::stored : use);
    if (base->owned)
        discard(*base);
    return result;
}

Result<Value> Function::assign(const Assign& assignment, bool yields_value) {
    const auto local = locals.find(assignment.target.id);
    const bool direct = local != locals.end() && !local->second.place.indirect &&
                        local->second.place.union_size.empty();
    auto source = value(assignment.source, !yields_value && direct ? Use::immediate : Use::stored);
    if (!source || !source->reaches())
        return source;
    auto destination = place(assignment.target);
    if (!destination)
        return destination.error();
    if (destination->type == Compctx::never_type)
        return never;
    if (yields_value) {
        // Copy the value into the destination while retaining the expression result.
        assign_value(*destination, {source->type, source->text, false});
        mark_field_written(assignment.target.id);
        return source;
    }
    assign_value(*destination, *source);
    mark_field_written(assignment.target.id);
    return Value{};
}

Result<Value> Function::update(const Update& op, Span span, bool yields_value) {
    auto target = place(op.target);
    if (!target)
        return target.error();
    if (target->type == Compctx::never_type)
        return never;
    const bool simple_operand = simple_value(op.operand.id);
    auto before = read(*target, span, !(yields_value && op.old_value) && simple_operand ?
                                    Use::immediate : Use::stored);
    if (!before)
        return before.error();
    auto rhs = value(op.operand, simple_operand ? Use::immediate : Use::stored);
    if (!rhs || !rhs->reaches())
        return rhs;
    auto after = computed(target->type, arithmetic(program.runtime, op.op,
        ctx.basetype_kind(target->type), before->at_least(Precedence::unary),
        rhs->at_least(Precedence::unary)), yields_value ? Use::stored : Use::immediate);
    assign_value(*target, after);
    if (!yields_value)
        return Value{};
    return op.old_value ? *before : after;
}

void Function::mark_field_written(CompentRef id) {
    auto current = locals.find(id);
    if (current == locals.end())
        return;
    if (!current->second.default_flag.empty())
        line(current->second.default_flag + " = true;");
    if (current->second.components) {
        const auto& structure = type_as<Struct>(ctx[types.underlying(current->second.place.type)]);
        for (auto field : structure.fields)
            if (auto child = ctx.find_field_place(id, field))
                mark_field_written(*child);
    }
}

Status Function::declare(const Declare& declaration, std::optional<std::string> parameter) {
    const auto id = declaration.region.id;
    const auto type = ctx.region_of(id)->type;
    const auto* field = std::get_if<FieldPlace>(&ctx[id]);
    auto existing = field ? locals.find(field->base) : locals.end();
    Local local{{type, {}}, {}, declaration.components};
    if (existing != locals.end() && existing->second.components) {
        const auto& parent = existing->second.place;
        local.place.text = parent.text + "." + types.field(parent.type, ctx.field_position(*field));
        local.place.owner = parent.owner;
        if (program.conditional_fields.contains(id))
            local.default_flag = variable("bool", "field_written", "false");
    } else {
        auto named = program.names.find(id);
        const std::string_view binding = named == program.names.end() ? std::string_view{} : named->second;
        if (program.boxed.contains(id)) {
            const auto cell_type = types.cell(type);
            local.cell = variable(cell_type + " *", "local", "isc_allocate(sizeof(" + cell_type + "))", binding);
            line(local.cell + "->owner.refs = 1;");
            if (types.managed(type))
                line(local.cell + "->owner.destroy = isc_destroy_cell" + number(type) + ";");
            local.place.text = local.cell + "->value";
            local.place.owner = "&" + local.cell + "->owner";
            scopes.back().cleanup.push_back({"isc_release(" + local.place.owner + ");", {}});
        } else if (parameter) {
            local.place.text = *parameter;
            if (types.managed(type)) {
                line(types.ownership_name(type, Ownership::retain) + "(" + local.place.text + ");");
                track({type, local.place.text, true});
            }
            parameter.reset();
        } else {
            const auto managed = types.managed(type);
            if (declaration.initial && !declaration.components && !field) {
                const auto& node = ctx[declaration.initial->id];
                const auto* expr = std::get_if<Expr>(&node);
                // Keep a shared destination for control flow written as C statements.
                const auto* conditional = expr ? std::get_if<Conditional>(&expr->as) : nullptr;
                const bool uses_statements = value_tree(node) || (conditional && !boolean_result(*conditional) &&
                    !inline_condition(declaration.initial->id));
                if (!uses_statements) {
                    const auto declaration_line = body.size();
                    body.push_back({Line::omitted, {}});
                    open_block("{", false);
                    enter();
                    auto initial = value(*declaration.initial, Use::initializer);
                    if (!initial)
                        return initial.error();
                    if (!initial->reaches()) {
                        leave(false);
                        close_block();
                        return std::monostate{};
                    }
                    const bool staged = blocks.back().required;
                    if (staged) {
                        // The region outlives its initializer's intermediate values.
                        local.place.text = fresh("local", binding);
                        body[declaration_line] = {Line::text, types.type(type) + ' ' + local.place.text + ";"};
                        if (blocks.size() > 1)
                            blocks[blocks.size() - 2].required = true;
                        line(local.place.text + " = " + initial->text + ";");
                    } else {
                        leave(true);
                        close_block();
                        local.place.text = variable(types.type(type), "local",
                            initial->initializer.empty() ? initial->text : initial->initializer, binding);
                    }
                    if (managed && !initial->owned && !initial->initializes_owned)
                        line(types.ownership_name(type, Ownership::retain) + "(" + local.place.text + ");");
                    clear(*initial);
                    if (staged) {
                        leave(true);
                        close_block();
                    }
                    track({type, local.place.text, managed});
                    remember(id, std::move(local));
                    return std::monostate{};
                }
            }
            local.place.text = variable(types.type(type), "local", managed ? "{0}" : "", binding);
            track({type, local.place.text, managed});
        }
    }
    const auto destination = local.place;
    remember(id, std::move(local));
    if (parameter) {
        assign_value(destination, Value{type, std::move(*parameter), false});
    } else if (declaration.initial) {
        open_block("{", false);
        enter();
        auto initialized = !declaration.components && !field && destination.owner == "NULL"
            ? value_into(*declaration.initial, Value{type, destination.text}, Boundary::existing)
            : assign({declaration.region, *declaration.initial}, false);
        if (!initialized)
            return initialized.error();
        leave(initialized->reaches());
        close_block();
    }
    return std::monostate{};
}
} // namespace islang::native_c
