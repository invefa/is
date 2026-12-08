#include "captures.hpp"
#include "compiler/compctx.hpp"

namespace islang {
namespace {
struct References {
    std::set<CompentRef> locals;
    std::set<CompentRef> regions;
    std::set<CompentRef> fns;
    std::set<CompentRef> fn_values;
};

class Collect {
    const Compctx& ctx;
    bool include_local;
    References refs;
    std::set<CompentRef> visited;
    std::vector<CompentRef> pending;

    void add(CompentRef id) { pending.push_back(id); }
    void add(EntRef ref) { add(ref.id); }
    void add(std::optional<EntRef> ref) { if (ref) add(*ref); }
    void add(const std::vector<EntRef>& refs) {
        for (auto ref : refs)
            add(ref);
    }

    void visit(const SemTree& tree) {
        for (const auto& step : tree.statements)
            std::visit([this](const auto& item) { visit(item); }, step);
        add(tree.tail);
    }

    void visit(const Declare& item) {
        refs.locals.insert(item.region.id);
        add(item.initial);
    }

    void visit(const Assign& item) { add(item.target); add(item.source); }
    void visit(const Default& item) { add(item.target); add(item.source); }
    void visit(const Finish& item) { add(item.instance); }
    void visit(const DoStmt& item) { add(item.value); }
    void visit(const Defer& item) { add(item.value); }

    void visit(const ExprAs& expr) {
        std::visit([this](const auto& item) { visit(item); }, expr);
    }

    void visit(const Read& item) { add(item.region); }
    void visit(const BinaryExpr& item) { add(item.lhs); add(item.rhs); }
    void visit(const Comparison& item) { add(item.lhs); add(item.rhs); }
    void visit(const SpanStride& item) { add(item.high); add(item.low); }
    void visit(const Update& item) { add(item.target); add(item.operand); }
    void visit(const AssignmentExpr& item) { visit(item.program); }
    void visit(const Conditional& item) {
        add(item.condition);
        add(item.consequent);
        add(item.alternative);
    }

    void visit(const Match& item) { visit(item.program); }
    void visit(const EnumComponent& item) { add(item.subject); }

    void visit(const SliceRange& item) { add(item.base); add(item.lower); add(item.upper); }
    void visit(const Length& item) { add(item.operand); }
    void visit(const Address& item) { add(item.place); }
    void visit(const Assert& item) { add(item.condition); }
    void visit(const While& item) { add(item.condition); add(item.body); add(item.alternative); }
    void visit(const Exit& item) { add(item.value); }
    void visit(const FnCall& item) {
        // A known call target is a dependency, but does not itself escape as a value.
        if (std::holds_alternative<Fn>(ctx[item.callee.id]))
            refs.fns.insert(item.callee.id);
        else
            add(item.callee);
        add(item.arguments);
    }

    void visit(CompentRef id) {
        const auto& compent = ctx[id];
        if (const auto* region = std::get_if<Region>(&compent)) {
            if (!region->is_static)
                refs.regions.insert(id);
        } else if (std::holds_alternative<Fn>(compent)) {
            refs.fns.insert(id);
            refs.fn_values.insert(id);
        } else if (include_local && std::holds_alternative<Pack>(compent)) {
            for (auto part : std::get<Pack>(compent).parts)
                add(part);
        } else if (include_local && std::holds_alternative<Space>(compent)) {
            const auto& space = std::get<Space>(compent);
            for (const auto& member : space.exports)
                add(member.target);
            for (const auto& step : space.initialization)
                if (const auto* region = std::get_if<EntRef>(&step))
                    add(*region);
        } else if (const auto* expr = std::get_if<Expr>(&compent)) {
            visit(expr->as);
        } else if (const auto* place = std::get_if<FieldPlace>(&compent)) {
            if (!ctx.region_of(id)->is_static)
                add(place->base);
        } else if (const auto* place = std::get_if<ArrayIndex>(&compent)) {
            add(place->base);
            add(place->index);
        } else if (const auto* place = std::get_if<Dereference>(&compent)) {
            add(place->pointer);
        } else if (const auto* member = std::get_if<UnionMember>(&compent)) {
            add(member->base);
        } else if (const auto* scope = std::get_if<Scope>(&compent)) {
            visit(scope->body);
        } else if (const auto* init = std::get_if<InstanceInit>(&compent)) {
            visit(init->program);
        } else if (const auto* init = std::get_if<StructInit>(&compent)) {
            const auto& fields = type_as<Struct>(ctx[init->type]).fields;
            for (std::size_t i = 0; i < fields.size(); ++i)
                add(ctx.field_initializer(fields[i], init->arguments, i, {}));
        } else if (const auto* init = std::get_if<TupleInit>(&compent)) {
            add(init->parts);
        } else if (const auto* init = std::get_if<ArrayInit>(&compent)) {
            if (init->program)
                visit(*init->program);
            else
                add(init->elements);
        } else if (const auto* init = std::get_if<UnionInit>(&compent)) {
            add(init->initial);
        } else if (const auto* init = std::get_if<EnumInit>(&compent)) {
            add(init->payload);
        }
    }

    References finish() {
        while (!pending.empty()) {
            auto id = pending.back();
            pending.pop_back();
            if (visited.insert(id).second)
                visit(id);
        }
        if (include_local)
            refs.regions.merge(refs.locals);
        else
            for (auto id : refs.locals)
                refs.regions.erase(id);
        return std::move(refs);
    }

public:
    explicit Collect(const Compctx& ctx, bool include_local = false)
        : ctx(ctx), include_local(include_local) {}

    References scan(const SemTree& entry) {
        visit(entry);
        return finish();
    }

    References scan(const Fn& fn) {
        refs.locals.insert(fn.parameters.begin(), fn.parameters.end());
        add(fn.body);
        return finish();
    }
};
} // namespace

FnCaptures find_captures(const SemTree& entry, const Compctx& ctx,
                         std::span<const FnExport> exports, std::set<CompentRef>* fn_values) {
    auto roots = Collect(ctx).scan(entry);
    if (fn_values)
        fn_values->merge(roots.fn_values);
    std::vector<CompentRef> pending(roots.fns.begin(), roots.fns.end());
    for (const auto& item : exports)
        pending.push_back(item.target.id);
    std::map<CompentRef, References> functions;
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        if (functions.contains(id))
            continue;
        auto refs = Collect(ctx).scan(std::get<Fn>(ctx[id]));
        if (fn_values)
            fn_values->merge(refs.fn_values);
        pending.insert(pending.end(), refs.fns.begin(), refs.fns.end());
        functions.emplace(id, std::move(refs));
    }

    // Constructing another fn needs its captures, including through recursive edges.
    bool changed;
    do {
        changed = false;
        for (auto& [id, refs] : functions)
            for (auto callee : refs.fns) {
                if (callee == id)
                    continue;
                for (auto region : functions.at(callee).regions)
                    if (!refs.locals.contains(region))
                        changed |= refs.regions.insert(region).second;
            }
    } while (changed);

    FnCaptures captures;
    for (auto& [id, refs] : functions)
        captures.emplace(id, std::move(refs.regions));
    return captures;
}

std::set<CompentRef> referenced_regions(const SemTree& entry, const Compctx& ctx, bool include_local) {
    auto regions = Collect(ctx, include_local).scan(entry).regions;
    for (auto& [function, captures] : find_captures(entry, ctx))
        regions.merge(captures);
    return regions;
}

std::set<CompentRef> declared_regions(const SemTree& entry, const Compctx& ctx) {
    return Collect(ctx).scan(entry).locals;
}
} // namespace islang
