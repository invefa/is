#pragma once
#include "elaborate.hpp"
#include <set>

namespace islang {
class Elaborator {
    const parser::Parsent&                 parsent;
    std::shared_ptr<const parser::Parsent> source;
    Compctx&                               ctx;
    Occurrences*                           occurrences;
    const Sources*                         sources;
    const semantic::Scope&                 builtins;
    std::map<std::size_t, Result<CompentRef>> modules;
    std::set<CompentRef>                   owned;

    std::size_t next_exit{};
    std::size_t form_depth{};

    struct Pending {
        parser::ParsentRef     definition;
        const semantic::Scope* environment;
        bool                   active{};
        bool                   file_scope{};
    };

    std::map<CompentRef, Pending> pending;

    struct FnBody {
        parser::ParsentRef definition;
        semantic::Scope    environment;
    };

    std::map<CompentRef, FnBody> pending_fns;

    Status complete_fn(CompentRef id);
    Status elaborate_fn_body(CompentRef id, const FnBody& body);

    Result<CompentRef> space(const parser::Scope& block, semantic::Scope& local, Span span,
                             bool file_scope = false);
    Result<CompentRef> elaborate_mod(parser::ParsentRef ref, Span span);

    Result<CompentRef> complete_binding(CompentRef slot, Span where);

    Result<CompentRef> elaborate_path(const parser::Path& path, const semantic::Scope& env,
                                      std::optional<CompentRef> inferred_type = {});

    Result<CompentRef> elaborate_dot(const parser::Dot& dot, const semantic::Scope& env);
    Result<CompentRef> elaborate_constexpr(parser::ParsentRef ref, const semantic::Scope& env);
    void               declare_region(SemTree& scope, EntRef region, std::optional<EntRef> initial);
    Result<CompentRef> elaborate_struct_init(const parser::StructInit& form,
                                             const semantic::Scope&    env,
                                             std::optional<CompentRef> expected = {});

    Result<EntRef> use(parser::ParsentRef ref, const semantic::Scope& env);

    Result<CompentRef> elaborate_literal(const parser::Literal& literal, Span span,
                                         std::optional<CompentRef> expected = {});

    EntRef as_value(EntRef use);

    enum class Access { normal, raw };
    enum class Admission { unowned, constructed_here };

    void record(Span range, CompentRef entity, OccurrenceRole role) const;

    Result<CompentRef> interpret(CompentRef id, Span span, Access access,
                                 std::optional<OccurrenceRole> role = {});

    Result<CompentRef> resolve_name(CompentRef id, Span span);

    Result<CompentRef> evaluate_constscope(CompentRef id, Span span);

    Result<CompentRef> elaborate_type(parser::ParsentRef ref, const semantic::Scope& env);

    Result<CompentRef> elaborate_compent(parser::ParsentRef ref, const semantic::Scope& env,
                                         Access access             = Access::normal,
                                         bool*  constructed_region = nullptr);

    Result<CompentRef> elaborate_node(parser::ParsentRef ref, const semantic::Scope& env,
                                      Access access, bool* constructed_region);

    Result<CompentRef> call_fn(const parser::Call& call, const semantic::Scope& env, Span span);

    Result<CompentRef> elaborate_form(parser::ParsentRef ref, const semantic::Scope& env);

    Result<CompentRef> apply_form(const parser::FormApplication& application,
                                 const semantic::Scope& env, Span span,
                                 bool* constructed_region);

    Result<CompentRef> run_form(const FormBody& body, const std::vector<EntRef>& arguments, Span span);

    Result<CompentRef> conditional(const parser::Conditional& form, const semantic::Scope& env,
                                   Span span);

    Result<CompentRef> elaborate_exit(const parser::Exit& form, const semantic::Scope& env,
                                      Span span);

    Result<CompentRef> elaborate_while(const parser::While& form, const semantic::Scope& env,
                                       Span span);

    Result<CompentRef> logical_not(const parser::LogicalNot& form, const semantic::Scope& env,
                                   Span span);

    Result<CompentRef> binary_expression(const parser::Binary& form, const semantic::Scope& env);

    Result<CompentRef> region(const parser::Let& form, const semantic::Scope& env, Span span,
                              bool* constructed_region);

    Result<CompentRef> elaborate_array(const parser::Subscript& form, const semantic::Scope& env);

    Result<CompentRef> elaborate_tuple(const parser::Tuple& form, const semantic::Scope& env);

    Result<CompentRef> elaborate_fn(const parser::Fn& form, const semantic::Scope& env, Span span,
                                    bool defer_body = false);

    Result<CompentRef> construct(const parser::Scope& block, semantic::Scope& local, Span span);

    Status import(const parser::Import& item, semantic::Scope& local);

    Result<CompentRef> elaborate_enum(const parser::Enum& form, const semantic::Scope& env);
    Result<std::vector<CompentRef>> elaborate_regions(const parser::Scope& block,
                                                      semantic::Scope& local, Span span,
                                                      std::vector<CompentRef>* static_regions);

    std::optional<CompentRef> lookup_member(CompentRef parent, std::string_view name) const;

    Result<std::optional<EntRef>> declaration(const parser::Declaration& decl, semantic::Scope& env,
                                              Admission admission = Admission::unowned);

public:
    Elaborator(std::shared_ptr<const parser::Parsent> input, Compctx& ctx, Occurrences* occurrences,
               const Sources* sources, const semantic::Scope& builtins)
        : parsent(*input), source(std::move(input)), ctx(ctx), occurrences(occurrences),
          sources(sources), builtins(builtins) {}

    Result<SemTree> body(const parser::Scope& block, semantic::Scope& env,
                         std::vector<Diag>* diagnostics = nullptr);

private:
    Result<EntRef> runtime_value(parser::ParsentRef ref, const semantic::Scope& env,
                                 std::optional<CompentRef> expected = {});
};
} // namespace islang
