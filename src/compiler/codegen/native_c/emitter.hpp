#pragma once

#include "types.hpp"
#include "compiler/project/project.hpp"
#include "compiler/semantic/captures.hpp"

namespace islang::native_c {
std::string number(std::size_t index);
std::string number(CompentRef index);

struct Program {
    const Compctx& ctx;
    Runtime runtime;
    Types types;
    const CheckedProjection& checked;
    std::set<CompentRef> conditional_fields;
    std::set<CompentRef> fn_values;
    FnCaptures captures;
    std::set<CompentRef> boxed;
    std::set<CompentRef> addressed;
    std::map<CompentRef, std::string> names;
    std::map<CompentRef, std::size_t> fn_ids;
    std::map<CompentRef, std::string> globals;

    Program(const Compctx& ctx, const Bindings& bindings, const SemTree& entry,
            std::span<const FnExport> exports, const CheckedProjection& checked);
    std::string fn_name(CompentRef id) const;
    static std::string argument(const Fn& fn, std::size_t index);
    static std::string capture_argument(CompentRef region);
    bool borrows_captures(CompentRef id) const;
    bool takes_env(CompentRef id) const;
    std::string env_type(CompentRef id) const;
    std::string global(CompentRef id);
    std::string signature(CompentRef id);
    void write_env(CompentRef id, std::ostream& out);
    Status write_export(const FnExport& symbol, std::ostream& out);
};

enum class Precedence { logical_or, logical_and, equality, relational, additive, unary, postfix };

struct Value {
    CompentRef type{Compctx::unit};
    std::string text{};
    bool owned{};
    bool deferred{};
    std::string initializer{};
    // A deferred initializer that hands its ownership directly to the declared slot.
    bool initializes_owned{};
    Precedence precedence{Precedence::postfix};
    bool reaches() const { return type != Compctx::never_type; }
    std::string at_least(Precedence minimum) const {
        return precedence < minimum ? "(" + text + ")" : text;
    }
};
inline const Value never{Compctx::never_type, {}};

struct Place {
    CompentRef type;
    std::string text;
    std::string owner{"NULL"};
    std::string union_size{};
    bool indirect{};
};

struct Local {
    Place place;
    std::string cell;
    bool components{};
    std::string default_flag{};
};

class Function {
    enum class Use { stored, immediate, initializer };
    enum class Boundary { automatic, existing };
    enum class Sink { store, assertion, return_ };

    struct Line {
        enum Kind { text, label, open, close, next, omitted } kind;
        std::string code;
    };

    struct Block {
        std::size_t opening;
        bool required;
    };

    struct Initializer {
        std::string designator;
        EntRef input;
    };

    struct ScopeFrame {
        struct Cleanup {
            std::string code;
            std::string temporary;
            std::optional<EntRef> deferred{};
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
    std::vector<Line> body;
    std::vector<Block> blocks;
    std::map<CompentRef, Local> locals;
    std::map<ExitId, Target> targets;
    std::vector<ScopeFrame> scopes;
    std::size_t serial{};

    std::string fresh(std::string_view label, std::string_view binding = {});
    void line(std::string_view text);
    void label(std::string_view name);
    void open_block(std::string code = "{", bool required = true);
    void next_block(std::string code);
    void close_block();
    void enter();
    void cleanup(std::size_t depth);
    std::optional<Diag> cleanup_error;
    void leave(bool normal);
    void remember(CompentRef id, Local local);
    std::string variable(std::string_view type, std::string_view hint, std::string_view initial,
                         std::string_view name = {});
    void track(const Value& value, bool temporary = false);
    Value temporary(CompentRef type, std::string_view hint, bool clean = true);
    Value computed(CompentRef type, std::string expression, Use use = Use::stored,
                   bool borrowed = false, Precedence precedence = Precedence::postfix);
    bool simple_value(CompentRef id) const;
    bool inline_index(CompentRef id) const;
    bool fixed_subscript(const ArrayIndex& index) const;
    bool inline_call(const FnCall& call) const;
    bool inline_condition(CompentRef id) const;
    bool stable_local(CompentRef id) const;
    EntRef read_source(EntRef ref) const;
    std::string unsigned_offset(EntRef ref, const Value& value) const;
    void clear(Value value);
    void discard(Value value);
    void move(const Place& destination, Value value);
    void move(const Value& destination, Value value);
    void assign_value(const Place& destination, Value value);
    void mark_field_written(CompentRef id);

    Result<Place> place(EntRef ref);
    Result<std::string> index_access(CompentRef type, std::string_view base, EntRef index,
                                     bool bounds_proven);
    Result<Value> read(Place place, Span span, Use use = Use::stored);
    Result<Value> subscript(const ArrayIndex& index, Span span, Use use);
    Result<Value> union_read(const Place& place);
    Result<Value> fn_value(CompentRef id, Span span, Use use);
    Result<Value> call(const FnCall& call, CompentRef type, Use use);
    Result<Value> slice(const SliceRange& range, CompentRef type, Span span);
    Result<Value> assign(const Assign& assignment, bool yields_value);
    Result<Value> update(const Update& op, Span span, bool yields_value = true);
    Result<Value> branch(const Conditional& branch, CompentRef type, std::optional<Value> into = {},
                         Sink sink = Sink::store);
    Result<Value> loop(const While& loop, CompentRef type);
    Result<Value> exit(const Exit& exit, Span span);
    Result<Value> expression(const Expr& expr, Span span, Use use);
    bool boolean_result(const Conditional& branch) const;
    Result<Value> consume(EntRef ref, Sink sink, Boundary boundary = Boundary::automatic);
    Result<Value> aggregate(CompentRef type, std::span<const Initializer> inputs, Use use,
                            std::optional<std::size_t> tag = {});
    static const SemTree* value_tree(const Compent& entity);
    Result<Value> value(EntRef ref, Use use = Use::stored, Boundary boundary = Boundary::automatic);
    Result<Value> value_into(EntRef ref, const Value& destination,
                             Boundary boundary = Boundary::automatic);
    Result<bool> statement(const SemNode& node);
    Result<Value> tree(const SemTree& tree, std::optional<Value> into = {},
                       Boundary boundary = Boundary::automatic, Sink sink = Sink::store,
                       bool match = false);
    bool alias_match_subject(const SemNode& node);

    Status declare(const Declare& declaration, std::optional<std::string> parameter = {});
    void write_function(std::string_view signature, std::ostream& out);

public:
    explicit Function(Program& program);
    Status write(CompentRef id, std::ostream& out);
    Status entry(const SemTree& tree, std::ostream& out);
};
} // namespace islang::native_c
