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
    body << std::string(indent * 4, ' ') << text << '\n';
}

void Function::label(std::string_view name) {
    body << name << ": ;\n";
}

void Function::enter() { scopes.emplace_back(); }

void Function::cleanup(std::size_t depth) {
    for (auto i = scopes.size(); i > depth; --i)
        for (auto step = scopes[i - 1].cleanup.rbegin(); step != scopes[i - 1].cleanup.rend(); ++step)
            line(step->code);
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

Value Function::computed(CompentRef type, std::string expression, Use use, bool borrowed) {
    if (type == Compctx::unit || type == Compctx::never_type) {
        line(expression + ";");
        return type == Compctx::unit ? Value{} : never;
    }
    const auto managed = types.managed(type);
    if (use == Use::initializer || (use == Use::immediate && !managed))
        return {type, "(" + std::move(expression) + ")", false, true, {}, managed && !borrowed};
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
        line("(void)" + value.text + ";");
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
    if (destination.indirect) {
        program.runtime.require(Support::live_check);
        program.runtime.require(Support::init_check);
        line("isc_live(" + destination.owner + ");");
        line("isc_initialized(" + destination.initialized + ", true);");
    }
    if (destination.union_size != "NULL" && representation_bytes(ctx.basetype_kind(destination.type))) {
        program.runtime.require(Support::union_write);
        auto stored = computed(destination.type, value.text);
        if (destination.indirect) {
            line("if (" + destination.union_size + ") {");
            ++indent;
        }
        line("isc_union_write(" + address(destination.text) + ", &" + stored.text +
             ", sizeof " + stored.text + ", " + destination.union_size + ");");
        if (destination.indirect) {
            --indent;
            line("} else {");
            ++indent;
            move(destination, stored);
            --indent;
            line("}");
        }
        return;
    }
    move(destination, std::move(value));
    if (!destination.indirect && destination.initialized != "NULL")
        line("*(" + destination.initialized + ") = true;");
}

Result<std::string> Function::index_access(CompentRef type, std::string_view base, EntRef index) {
    type = types.underlying(type);
    if (has_type<Tuple>(ctx[type]) || has_type<Struct>(ctx[type])) {
        auto position = ctx.integer_value(index.id);
        if (!position || *position < 0)
            return invalid(index.span, "product requires a fixed component index");
        return "(" + std::string(base) + ")." + types.field(type, static_cast<std::size_t>(*position));
    }
    auto offset = value(index, Use::immediate);
    if (!offset)
        return offset.error();
    if (!offset->reaches())
        return std::string{};
    auto result = "(" + std::string(base) + ")";
    const auto* array = type_if<Array>(&ctx[type]);
    const auto extent = array ? number(static_cast<std::size_t>(array->extent)) : result + ".length";
    if (array) {
        auto constant = ctx.integer_value(index.id);
        if (constant && *constant >= 0 && static_cast<std::uint64_t>(*constant) < array->extent)
            return result + ".data[" + number(static_cast<std::size_t>(*constant)) + "]";
    }
    // Evaluate the index at the point where the location is selected.
    program.runtime.require(Support::index);
    auto checked = variable("uint64_t", "index", "isc_index((uint64_t)" + offset->text + ", " + extent + ")");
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
        projected.text = "(" + base->text + ")." + member;
        projected.type = ctx.region_of(ref.id)->type;
        projected.union_size = "NULL";
        return projected;
    }
    if (const auto* subscript = std::get_if<ArrayIndex>(&compent)) {
        auto base = place(subscript->base);
        if (!base || base->type == Compctx::never_type)
            return base;
        auto projected = *base;
        auto selection = index_access(base->type, base->text, subscript->index);
        if (!selection)
            return selection.error();
        if (selection->empty())
            return Place{Compctx::never_type, {}};
        projected.text = *selection;
        projected.type = subscript->type;
        projected.union_size = "NULL";
        return projected;
    }
    if (const auto* member = std::get_if<UnionMember>(&compent)) {
        auto base = place(member->base);
        if (!base || base->type == Compctx::never_type)
            return base;
        auto projected = *base;
        const auto& storage = type_as<Union>(ctx[types.underlying(base->type)]);
        const auto index = std::ranges::find(storage.regions, member->member) - storage.regions.begin();
        projected.union_size = address("(" + base->text + ").initialized");
        projected.text = "(" + base->text + ").data." + types.field(base->type, index);
        projected.type = ctx.region_of(member->member)->type;
        return projected;
    }
    if (const auto* indirect = std::get_if<Dereference>(&compent)) {
        auto pointer = value(indirect->pointer);
        if (!pointer)
            return pointer.error();
        if (!pointer->reaches())
            return Place{Compctx::never_type, {}};
        program.runtime.require(Support::live_check);
        line("isc_live(" + pointer->text + ".owner);");
        return Place{indirect->type, "(*" + pointer->text + ".address)", pointer->text + ".owner",
                     pointer->text + ".initialized", pointer->text + ".union_size", true, *pointer};
    }
    return invalid(ref.span, "place has no storage in this function");
}

Result<Value> Function::union_read(const Place& place) {
    program.runtime.require(place.type == Compctx::bool_type ? Support::union_bool : Support::union_read);
    auto result = temporary(place.type, "member");
    const auto read = "isc_union_read(&" + result.text + ", " + address(place.text) +
        ", sizeof " + result.text + ", " + place.union_size + ");";
    if (place.indirect) {
        line("if (" + place.union_size + ") {");
        ++indent;
    }
    if (place.type == Compctx::bool_type)
        line(result.text + " = isc_union_bool(" + address(place.text) + ", " + place.union_size + ");");
    else
        line(read);
    if (place.indirect) {
        --indent;
        line("} else {");
        ++indent;
        line(result.text + " = " + place.text + ";");
        --indent;
        line("}");
    }
    return result;
}

Result<Value> Function::read(Place place, Span, Use use, bool for_update) {
    if (place.type == Compctx::never_type)
        return never;
    if (place.type == Compctx::unit)
        return Value{};
    if (place.indirect) {
        program.runtime.require(Support::live_check);
        program.runtime.require(Support::init_check);
        line("isc_live(" + place.owner + ");");
        line("isc_initialized(" + place.initialized + ", " + (for_update ? "true" : "false") + ");");
    }
    if (place.pointer)
        use = Use::stored;
    auto result = place.union_size != "NULL" && representation_bytes(ctx.basetype_kind(place.type))
        ? union_read(place) : Result<Value>{computed(place.type, std::move(place.text), use, true)};
    if (place.pointer && !for_update)
        discard(*place.pointer);
    return result;
}

Result<Value> Function::subscript(const ArrayIndex& index, Span span, Use use) {
    if (simple_value(index.index.id) && ctx.place_of(index.base.id)) {
        auto base = place(index.base);
        if (!base)
            return base.error();
        if (base->type == Compctx::never_type)
            return never;
        auto selection = index_access(base->type, base->text, index.index);
        if (!selection)
            return selection.error();
        if (selection->empty())
            return never;
        return read({index.type, *selection, base->owner, base->initialized, "NULL",
                     base->indirect, base->pointer}, span, use);
    }
    auto base = value(index.base);
    if (!base || !base->reaches())
        return base;
    auto selection = index_access(base->type, base->text, index.index);
    if (!selection)
        return selection.error();
    if (selection->empty())
        return never;
    auto result = read({index.type, *selection}, span, base->owned ? Use::stored : use);
    discard(*base);
    return result;
}

Result<Value> Function::assign(const Assign& assignment, bool yields_value) {
    const auto local = locals.find(assignment.target.id);
    const bool direct = local != locals.end() && !local->second.place.indirect &&
                        local->second.place.union_size == "NULL";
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
        if (destination->pointer)
            discard(*destination->pointer);
        mark_initialized(assignment.target.id, true);
        return source;
    }
    assign_value(*destination, *source);
    if (destination->pointer)
        discard(*destination->pointer);
    mark_initialized(assignment.target.id, true);
    return Value{};
}

Result<Value> Function::update(const Update& op, Span span) {
    auto target = place(op.target);
    if (!target)
        return target.error();
    if (target->type == Compctx::never_type)
        return never;
    const bool simple_operand = simple_value(op.operand.id);
    auto before = read(*target, span, !op.old_value && simple_operand ? Use::immediate : Use::stored, true);
    if (!before)
        return before.error();
    auto rhs = value(op.operand, simple_operand ? Use::immediate : Use::stored);
    if (!rhs || !rhs->reaches())
        return rhs;
    auto after = computed(target->type, arithmetic(program.runtime, op.op, ctx.basetype_kind(target->type),
                                                    before->text, rhs->text));
    assign_value(*target, after);
    if (target->pointer)
        discard(*target->pointer);
    return op.old_value ? *before : after;
}

void Function::mark_initialized(CompentRef id, bool whole) {
    auto current = locals.find(id);
    if (current != locals.end() && current->second.components) {
        const auto& place = current->second.place;
        const auto& structure = type_as<Struct>(ctx[types.underlying(place.type)]);
        std::string ready = "true";
        for (auto field : structure.fields) {
            auto child_id = ctx.find_field_place(id, field);
            auto child = child_id ? locals.find(*child_id) : locals.end();
            if (child == locals.end()) {
                ready = "false";
                continue;
            }
            const auto& flag = child->second.place.initialized;
            if (whole) {
                if (flag != "NULL")
                    line("*(" + flag + ") = true;");
            } else if (flag != "NULL") {
                ready += " && *(" + flag + ")";
            }
        }
        if (place.initialized != "NULL")
            line("*(" + place.initialized + ") = " + ready + ";");
    }
    if (const auto* field = std::get_if<FieldPlace>(&ctx[id]); field && locals.contains(field->base))
        mark_initialized(field->base, false);
}

Status Function::declare(const Declare& declaration, std::optional<std::string> parameter) {
    const auto id = declaration.region.id;
    const auto type = ctx.region_of(id)->type;
    const auto* field = std::get_if<FieldPlace>(&ctx[id]);
    auto existing = field ? locals.find(field->base) : locals.end();
    Local local{{type, {}}, {}, declaration.components};
    if (existing != locals.end() && existing->second.components) {
        const auto& parent = existing->second.place;
        local.place.text = "(" + parent.text + ")." + types.field(parent.type, ctx.field_position(*field));
        local.place.owner = parent.owner;
        if (parent.owner == "NULL") {
            auto flag = variable("bool", "field_initialized", "false");
            local.place.initialized = "&" + flag;
        } else {
            program.runtime.require(Support::field_flag);
            auto flag = variable("bool *", "field_initialized", "isc_new_flag(" + parent.owner + ")");
            local.place.initialized = flag;
        }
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
            local.place.initialized = "&" + local.cell + "->initialized";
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
                const auto* array = std::get_if<ArrayInit>(&node);
                // Keep a shared destination for constructs that write their result across blocks.
                const bool uses_blocks = std::holds_alternative<Scope>(node) ||
                    std::holds_alternative<InstanceInit>(node) || (array && array->program) ||
                    (expr && (std::holds_alternative<Conditional>(expr->as) ||
                              std::holds_alternative<Match>(expr->as) ||
                              std::holds_alternative<AssignmentExpr>(expr->as)));
                if (!uses_blocks) {
                    auto initial = value(*declaration.initial, Use::initializer);
                    if (!initial)
                        return initial.error();
                    if (!initial->reaches())
                        return std::monostate{};
                    local.place.text = variable(types.type(type), "local",
                        initial->initializer.empty() ? initial->text : initial->initializer, binding);
                    if (managed && !initial->owned && !initial->initializes_owned)
                        line(types.ownership_name(type, Ownership::retain) + "(" + local.place.text + ");");
                    clear(*initial);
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
    if (declaration.components)
        mark_initialized(id, false);
    if (parameter) {
        assign_value(destination, Value{type, std::move(*parameter), false});
    } else if (declaration.initial) {
        auto initialized = !declaration.components && !field && destination.owner == "NULL"
            ? value_into(*declaration.initial, Value{type, destination.text})
            : assign({declaration.region, *declaration.initial}, false);
        if (!initialized)
            return initialized.error();
    }
    return std::monostate{};
}
} // namespace islang::native_c
