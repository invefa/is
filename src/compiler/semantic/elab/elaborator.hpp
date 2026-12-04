#pragma once
#include <functional>
#include "elaborate.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <set>
#include <span>

namespace islang {
class Elaborator {
    const parser::Parsent&                 parsent;
    std::shared_ptr<const parser::Parsent> source;
    Compctx&                               ctx;
    SemanticTrace*                         trace;
    const Sources*                         sources;
    const semantic::Scope&                 builtins;
    std::vector<Diag>*                     warnings;
    std::vector<FnExport>&                 native_exports;
    std::map<std::size_t, Result<CompentRef>> modules;
    std::set<CompentRef>                   adopted_regions;
    std::set<CompentRef>                   deferred_expressions;
    std::set<parser::ParsentRef>           warned_legacy_captures;

    std::size_t next_exit{};
    std::size_t form_depth{};
    std::vector<Span> form_definitions;

    struct Pending {
        parser::ParsentRef     definition;
        const semantic::Scope* environment;
        bool                   active{};
        bool                   file_scope{};
        std::optional<parser::BindingConstraint> constraint;
        const parser::Name* unbinding{};
    };

    std::map<CompentRef, Pending> pending;
    std::map<CompentRef, Diag> failed_bindings;

    using FnDefinition = std::variant<parser::ParsentRef, parser::Scope>;

    struct FnBody {
        FnDefinition    definition;
        semantic::Scope environment;
        bool            infer_result;
        Span            location{};
    };

    std::map<CompentRef, FnBody> pending_fns;
    std::set<CompentRef> inferring_fns;

    Status complete_fn(CompentRef id);
    Result<CompentRef> fn_from_proto(const FnProto& proto, FnDefinition definition,
                                    const semantic::Scope& env, Span span);
    Status elaborate_fn_body(CompentRef id, const FnBody& body);

    Result<CompentRef> elaborate_mod(parser::ParsentRef ref, Span span, const semantic::Scope& env);
    Result<FnExport> elaborate_export(const parser::Export& control, const semantic::Scope& env);

    Result<CompentRef> complete_binding(CompentRef slot, Span where);

    Result<CompentRef> elaborate_path(const parser::Path& path, const semantic::Scope& env,
                                      std::optional<CompentRef> inferred_type = {},
                                      bool direct = false);

    Result<CompentRef> elaborate_dot(const parser::Dot& dot, const semantic::Scope& env);
    Status elaborate_assignment(const parser::Assignment& assign, const semantic::Scope& env,
                                SemTree& scope, bool temporary, bool yields_value = false);
    Result<CompentRef> assignment_value(const parser::Assignment& assign,
                                        const semantic::Scope& env, bool temporary);
    Result<CompentRef> elaborate_constexpr(parser::ParsentRef ref, const semantic::Scope& env);
    Result<CompentRef> constexpr_comparison(const parser::Binary& binary,
                                            const semantic::Scope& env);
    void declare_region(SemTree& scope, EntRef region, std::optional<EntRef> initial,
                        bool use_defaults = true);
    void finish_fields(SemTree& program, EntRef place, std::optional<EntRef> initial);
    Result<CompentRef> elaborate_struct(const parser::Struct& syntax, semantic::Scope& local, Span span);
    Result<CompentRef> elaborate_union(const parser::Union& syntax, semantic::Scope& local, Span span);
    Result<CompentRef> elaborate_struct_init(const parser::BracedInit& syntax,
                                              const semantic::Scope& env, CompentRef type);
    Result<CompentRef> elaborate_union_init(const parser::BracedInit& syntax, CompentRef type);
    Result<CompentRef> elaborate_instance(const parser::BracedInit& syntax,
                                           const semantic::Scope& env, CompentRef type);
    Result<CompentRef> elaborate_braced_init(const parser::BracedInit& syntax,
                                             const semantic::Scope&    env,
                                             std::optional<CompentRef> expected = {});

    Result<EntRef> resolve_compent(parser::ParsentRef ref, const semantic::Scope& env);
    struct TupleExpansion {
        std::vector<EntRef> parts;
        Bindings members;
    };
    void record_list_expansion(Span span, std::size_t count, const Bindings& members,
                               std::optional<CompentRef> runtime_type = {});
    Result<std::optional<TupleExpansion>> expand_tuple(parser::ParsentRef ref, const semantic::Scope& env,
                                                       SemTree& program, bool allow_type = false);
    EntRef stage_value(EntRef value, SemTree& program);
    EntRef stage_pattern_subject(EntRef value, CompentRef type, SemTree& program);

    Result<CompentRef> elaborate_literal(const parser::Literal& literal, Span span,
                                         std::optional<CompentRef> expected = {});

    Result<CompentRef> elaborate_string(const parser::StringLiteral& literal, Span span);
    Result<CompentRef> elaborate_sum(const parser::SumType& syntax, const semantic::Scope& env);
    Result<CompentRef> elaborate_nominal(const parser::Type& syntax, const semantic::Scope& env);
    Result<CompentRef> elaborate_pointer(const parser::Pointer& syntax, const semantic::Scope& env);

    EntRef read_value(EntRef use);
    Diag type_mismatch(Span span, std::string message, CompentRef expected, CompentRef actual,
                       DiagId code = DiagId::invalid_operation) const;

    enum class Access { normal, raw, direct };
    enum class Admission { unowned, constructed_here };

    void record(Span range, CompentRef compent, OccurrenceRole role,
                std::optional<Span> declaration = {}) const;
    void record_type_path(Span range, CompentRef type, const semantic::Scope& env) const;
    Result<CompentRef> eval_constant(EntRef value);
    EvaluationResult<CompentRef> evaluate_value(EntRef value);

    Result<CompentRef> interpret(CompentRef id, Span span, Access access,
                                 std::optional<OccurrenceRole> role = {},
                                 std::optional<Span> declaration = {});

    Result<CompentRef> resolve_name(CompentRef id, Span span);
    const parser::Name* unbinding(const parser::Declaration& decl) const;

    Result<CompentRef> elaborate_constscope(parser::ParsentRef ref, const semantic::Scope& env,
                                              Access access);
    Result<CompentRef> elaborate_scope(const parser::Scope& block, semantic::Scope& local, Span span,
                                         bool* constructed_region);
    Result<CompentRef> force_constscope(CompentRef id, Span span);

    Result<CompentRef> elaborate_type(parser::ParsentRef ref, const semantic::Scope& env);
    Result<CompentRef> elaborate_constraint(parser::ParsentRef ref, const semantic::Scope& env);
    Result<bool> matches_constraint(EntRef target, CompentRef constraint,
                                    ConceptMembers* evidence = nullptr);
    Result<bool> test_concept_form(CompentRef form, EntRef argument, ConceptMembers* evidence);
    struct ConceptCheck {
        bool satisfied;
        ConceptMembers members;
    };
    using ConceptOperand = std::variant<EntRef, semantic::UnavailableReference>;
    Result<ConceptCheck> check_concept(CompentRef id, Span span, bool collect_members);
    Result<bool> check_requirements(const parser::Concept& syntax, const semantic::Scope& env,
                                    ConceptMembers* members);
    enum class ConceptProbeMode { requirement, structure };
    Result<ConceptOperand> probe_concept_operand(parser::ParsentRef ref, const semantic::Scope& env,
                                                ConceptProbeMode mode, ConceptMembers* members = nullptr);
    Result<CompentRef> evaluate_concept(CompentRef id, Span span);
    std::set<CompentRef> active_concepts;
    Result<CompentRef> invoke_form(const Form& form, const std::vector<EntRef>& arguments, Span span,
                                     const ConceptMembers* evidence = nullptr);

    struct PattCapture {
        parser::Name name;
        EntRef       value;
    };
    struct PattMatch {
        bool possible = true;
        std::optional<EntRef> condition;
        std::vector<PattCapture> captures;
    };
    using PattNames = std::map<std::string, Span, std::less<>>;
    Result<CompentRef> elaborate_patt(parser::ParsentRef ref, const semantic::Scope& env,
                                          std::optional<CompentRef> enumeration = {});
    Result<CompentRef> elaborate_patt(parser::ParsentRef ref, const semantic::Scope& env,
                                          std::optional<CompentRef> enumeration, PattNames& names);
    Status validate_patt(CompentRef pattern, Span span) const;
    Result<PattMatch> match_patt(CompentRef pattern, EntRef subject, bool runtime = false,
                                       std::optional<CompentRef> variant = {},
                                       std::span<const PattCapture> captures = {});
    Status destructure(const parser::Destructure& syntax, semantic::Scope& env, SemTree* program);
    Status bind_captures(const std::vector<PattCapture>& captures, semantic::Scope& env,
                         SemTree* program = nullptr, bool mut = false);
    std::optional<CompentRef> infer_form_result(const parser::Form& syntax, const Form& form,
                                               parser::ParsentRef result) const;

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

    Result<CompentRef> run_form(const FormBody& body, const std::vector<EntRef>& arguments, Span span,
                                const ConceptMembers* evidence);

    Result<CompentRef> conditional(const parser::Conditional& syntax, const semantic::Scope& env,
                                   Span span, std::optional<CompentRef> expected = {});

    Status bind_exit_label(semantic::ExitTarget& target, std::optional<parser::ParsentRef> label,
                           const semantic::Scope& env);
    Result<semantic::ExitTarget*> find_exit_label(parser::ParsentRef label, const semantic::Scope& env,
                                                  bool comptime = false);
    Result<CompentRef> elaborate_exit(const parser::Exit& syntax, const semantic::Scope& env,
                                      Span span);

    Result<CompentRef> elaborate_while(const parser::While& syntax, const semantic::Scope& env,
                                       Span span);

    Result<CompentRef> logical_not(const parser::LogicalNot& syntax, const semantic::Scope& env,
                                   Span span);

    Result<CompentRef> unary_expression(const parser::Unary& syntax, const semantic::Scope& env,
                                         Span span);
    Result<CompentRef> update(EntRef target, EntRef operand, BinaryOp op, bool old_value, Span span);
    Result<CompentRef> elaborate_update(const parser::Update& syntax, const semantic::Scope& env,
                                         Span span);
    Result<CompentRef> binary_expression(const parser::Binary& syntax, const semantic::Scope& env);

    Result<CompentRef> region(const parser::Let& syntax, const semantic::Scope& env, Span span,
                              bool* constructed_region);

    Result<CompentRef> elaborate_array(const parser::Subscript& syntax, const semantic::Scope& env);
    Result<CompentRef> elaborate_array_init(const parser::ArrayInit& syntax,
                                            const semantic::Scope& env, Span span,
                                            std::optional<CompentRef> expected = {});

    Result<CompentRef> elaborate_slice(const parser::Slice& syntax, const semantic::Scope& env,
                                        Span span);
    Result<CompentRef> elaborate_indirect(const parser::Indirect& syntax, const semantic::Scope& env,
                                           Span span);
    Result<CompentRef> elaborate_tuple(const parser::Tuple& syntax, const semantic::Scope& env,
                                       std::optional<CompentRef> expected = {});

    Result<CompentRef> elaborate_fn(const parser::Fn& syntax, const semantic::Scope& env, Span span,
                                    bool defer_body = false);

    enum class Construction { form, constscope };
    enum class ConstructUse { binding, result, effect, condition };

    struct ConstructionExit {
        std::optional<ExitId> destination{};
    };
    struct Constructed {
        CompentRef compent;
        std::optional<ConstructionExit> exit{};
    };

    struct ConstructionFrame {
        semantic::Scope& scope;
        Construction mode;
        std::vector<EntRef> regions;
    };

    Result<Constructed> construct(const parser::Scope& block, semantic::Scope& local, Span span,
                                   Construction mode, ConstructUse tail_use = ConstructUse::result);
    Result<Constructed> construct_expression(parser::ParsentRef ref, const semantic::Scope& env,
                                              Construction mode, ConstructUse use);
    Result<Constructed> construct_conditional(const parser::Conditional& condition,
                                               const semantic::Scope& env, Span span, ConstructUse use);
    Result<Constructed> complete_construction_value(EntRef value, ConstructUse use,
                                                     bool may_defer);
    Result<Constructed> execute_construction_block(const parser::Scope& block, ConstructionFrame& frame,
                                                   Span span, ConstructUse tail_use);
    Result<CompentRef> construct_assignment(const parser::Assignment& assignment, const semantic::Scope& env,
                                            Span span, ConstructUse use);

    Result<CompentRef> select_space(const parser::SpaceSelection& selection, const semantic::Scope& env);
    Result<CompentRef> select_members(CompentRef base, std::span<const parser::Name> names,
                                     const semantic::Scope& env, bool direct = true);
    Status import(const parser::Import& item, semantic::Scope& local, Space* exports = nullptr,
                  std::optional<EntRef>* effect = nullptr);
    bool adopt_region(CompentRef id);
    bool region_adopted(CompentRef id) const;
    void release_region(CompentRef id);
    std::set<CompentRef> needed_local_regions(const SemTree& program,
                                             std::span<const EntRef> candidates) const;

    Result<CompentRef> construct_variant(CompentRef id, const parser::Call& call,
                                          const semantic::Scope& env, Span span);
    Result<CompentRef> elaborate_match(const parser::Match& syntax, const semantic::Scope& env,
                                        Span span, std::optional<CompentRef> expected = {});
    Result<CompentRef> elaborate_enum(const parser::Enum& syntax, const semantic::Scope& env, Span span);
    Result<CompentRef> elaborate_enum_init(const parser::BracedInit& syntax,
                                           const semantic::Scope& env, CompentRef type);
    Result<CompentRef> initialize_variant(CompentRef id, parser::ParsentRef payload,
                                           const semantic::Scope& env);
    EntRef variant_test(EntRef subject, const EnumVariant& variant);
    EntRef variant_payload(EntRef subject, const EnumVariant& variant);
    Result<EntRef> inject_sum(EntRef value, CompentRef sum);
    Result<EntRef> runtime_sum_value(parser::ParsentRef ref, const semantic::Scope& env,
                                     CompentRef sum);
    Result<std::vector<CompentRef>> elaborate_regions(const parser::Scope& block,
                                                      semantic::Scope& local, Span span,
                                                      std::vector<CompentRef>* static_regions);

    const Binding* lookup_member(CompentRef parent, std::string_view name,
                                 const semantic::Scope* env = nullptr) const;
    Diag missing_member(CompentRef owner, const parser::Name& name,
                        const semantic::Scope* env = nullptr) const;
    static Diag unavailable_member(Diag diagnostic, const semantic::Scope& env);

    Status check_constraint(const std::optional<parser::BindingConstraint>& constraint,
                            CompentRef target, const semantic::Scope& env);
    Status establish_binding(const parser::Declaration& decl, CompentRef target,
                             semantic::Scope& env, bool unbind = false);
    Result<std::optional<EntRef>> declaration(const parser::Declaration& decl, semantic::Scope& env,
                                              Admission admission = Admission::unowned);

public:
    Result<CompentRef> space(const parser::Scope& block, semantic::Scope& local, Span span,
                             bool file_scope = false, std::vector<Diag>* diagnostics = nullptr);

    Elaborator(std::shared_ptr<const parser::Parsent> input, Compctx& ctx, SemanticTrace* trace,
               const Sources* sources, const semantic::Scope& builtins, std::vector<Diag>* warnings,
               std::vector<FnExport>& native_exports)
        : parsent(*input), source(std::move(input)), ctx(ctx), trace(trace),
          sources(sources), builtins(builtins), warnings(warnings), native_exports(native_exports) {}

    Result<SemTree> body(const parser::Scope& block, semantic::Scope& env,
                         std::vector<Diag>* diagnostics = nullptr,
                         std::optional<CompentRef> expected = {},
                         std::optional<CompentRef>* scoped_compent = nullptr,
                         const std::function<Status(parser::ParsentRef, const semantic::Scope&, SemTree&)>& expand = {});

private:
    Result<EntRef> runtime_value(parser::ParsentRef ref, const semantic::Scope& env,
                                 std::optional<CompentRef> expected = {});
};
} // namespace islang
