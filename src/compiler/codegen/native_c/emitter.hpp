#pragma once

#include "types.hpp"
#include "compiler/semantic/captures.hpp"
#include <sstream>

namespace islang::native_c {
std::string number(std::size_t index);
std::string number(CompentRef index);
std::string operation(std::string_view prefix, CompentRef type, const Types& types);

struct Program {
    const Compctx& ctx;
    Runtime runtime;
    Types types;
    FnCaptures captures;
    std::set<CompentRef> boxed;
    std::map<CompentRef, std::string> names;
    std::map<CompentRef, std::size_t> fn_ids;
    std::map<CompentRef, std::string> globals;
    std::set<CompentRef> addressable_functions;

    Program(const Compctx& ctx, const Bindings& bindings, const SemTree& entry,
            std::span<const FnExport> exports, std::span<const CompentRef> function_order);
    std::string fn_name(CompentRef id) const;
    static std::string argument(const Fn& fn, std::size_t index);
    std::string thunk(CompentRef id) const;
    std::string environment(CompentRef id) const;
    std::string global(CompentRef id);
    std::string signature(CompentRef id, bool thunk = false);
    void write_environment(CompentRef id, std::ostream& out);
    void write_thunk(CompentRef id, std::ostream& out);
    Status write_export(const FnExport& symbol, std::ostream& out);
};

struct Value {
    CompentRef type{Compctx::unit};
    std::string text{};
    bool owned{};
    bool deferred{};
    std::string initializer{};
    // A deferred initializer that hands its ownership directly to the declared slot.
    bool initializes_owned{};
    bool reaches() const { return type != Compctx::never_type; }
};
inline const Value never{Compctx::never_type, {}};

struct Place {
    CompentRef type;
    std::string text;
    std::string owner{"NULL"};
    std::string initialized{"NULL"};
    std::string union_size{"NULL"};
    bool indirect{};
    std::optional<Value> pointer{};
};

struct Local {
    Place place;
    std::string cell;
    bool components{};
};

class Function {
    enum class Use { stored, immediate, initializer };

    struct Initializer {
        std::string designator;
        EntRef input;
    };

    struct ScopeFrame {
        struct Cleanup {
            std::string code;
            std::string temporary;
        };
        std::vector<Cleanup> cleanup;
        std::vector<std::pair<CompentRef, std::optional<Local>>> replaced;
    };

    struct Target {
        Value result;
        std::string exit;
        std::string repeat;
        std::size_t depth;
        bool used{};
        bool continued{};
    };

    Program& program;
    std::optional<CompentRef> current_function;
    const Compctx& ctx;
    Types& types;
    std::ostringstream body;
    std::map<CompentRef, Local> locals;
    std::map<ExitId, Target> targets;
    std::vector<ScopeFrame> scopes;
    std::size_t serial{};
    unsigned indent{1};

    std::string fresh(std::string_view label, std::string_view binding = {});
    void line(std::string_view text);
    void label(std::string_view name);
    void enter();
    void cleanup(std::size_t depth);
    void leave(bool normal);
    void remember(CompentRef id, Local local);
    std::string variable(std::string_view type, std::string_view hint, std::string_view initial,
                         std::string_view name = {});
    void track(const Value& value, bool temporary = false);
    Value temporary(CompentRef type, std::string_view hint, bool clean = true);
    Value computed(CompentRef type, std::string expression, Use use = Use::stored,
                   bool borrowed = false);
    bool simple_value(CompentRef id) const;
    bool stable_local(CompentRef id) const;
    void clear(Value value);
    void discard(Value value);
    void move(const Place& destination, Value value);
    void move(const Value& destination, Value value);
    void assign_value(const Place& destination, Value value);
    void mark_initialized(CompentRef id, bool whole);

    Result<Place> place(EntRef ref);
    Result<std::string> index_access(CompentRef type, std::string_view base, EntRef index);
    Result<Value> read(Place place, Span span, Use use = Use::stored, bool for_update = false);
    Result<Value> subscript(const ArrayIndex& index, Span span, Use use);
    Result<Value> union_read(const Place& place);
    Result<Value> fn_value(CompentRef id, Span span, Use use);
    Result<Value> call(const FnCall& call, CompentRef type, Use use);
    Result<Value> slice(const SliceRange& range, CompentRef type, Span span);
    Result<Value> assign(const Assign& assignment, bool yields_value);
    Result<Value> update(const Update& op, Span span);
    Result<Value> branch(const Conditional& branch, CompentRef type, std::optional<Value> into = {});
    Result<Value> loop(const While& loop, CompentRef type);
    Result<Value> exit(const Exit& exit, Span span);
    Result<Value> expression(const Expr& expr, Span span, Use use);
    Result<Value> aggregate(CompentRef type, std::span<const Initializer> inputs, Use use,
                            std::optional<std::size_t> tag = {});
    Result<Value> value(EntRef ref, Use use = Use::stored);
    Result<Value> value_into(EntRef ref, const Value& destination);
    Result<bool> statement(const SemNode& node);
    Result<Value> tree(const SemTree& tree, std::optional<Value> into = {});

    Status declare(const Declare& declaration, std::optional<std::string> parameter = {});
    void write_function(std::string_view signature, std::ostream& out);

public:
    explicit Function(Program& program);
    Status write(CompentRef id, std::ostream& out);
    Status entry(const SemTree& tree, std::ostream& out);
};
} // namespace islang::native_c
