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
    parser::Parsent*                       fragments{};
    Compctx&                               ctx;
    SemanticTrace*                         trace;
    const Sources*                         sources;
    const semantic::LexicalScope&                 builtins;
    std::vector<Diag>*                     warnings;
    std::vector<FnExport>&                 native_exports;
    std::map<std::size_t, Result<CompentRef>> modules;
    std::set<std::size_t> active_modules{0};
    std::set<CompentRef>                   adopted_regions;
    std::set<CompentRef>                   pending_static_regions;
    std::set<CompentRef>                   space_owned_regions;
    std::set<SpaceSetup>                   admitted_space_setups;
    std::set<CompentRef>                   deferred_expressions;
    std::set<parser::ParsentRef>           warned_legacy_captures;

    std::size_t next_exit{};
    std::size_t form_depth{};
    bool constexpr_operators{};
    bool loading_prelude{};
    struct OperatorStage {
        bool& current;
        bool saved;
        OperatorStage(bool& stage, bool replacement) : current(stage), saved(stage) { current = replacement; }
        ~OperatorStage() { current = saved; }
    };
    std::vector<Span> form_definitions;
    std::vector<Span> redirected_scopes;
    std::optional<Span> pattern_subject_site;

    struct Pending {
        parser::ParsentRef     definition;
        const semantic::LexicalScope* environment;
        bool                   active{};
        bool                   file_scope{};
        std::optional<parser::BindingConstraint> constraint;
        const parser::Name* retained_binding{};
        std::vector<EntRef>* regions{};
        std::vector<std::pair<parser::ParsentRef, Span>> overloads{};
        bool starts_overload{};
        std::optional<Span> private_owner{};
        bool exported{};
    };

    std::map<CompentRef, Pending> pending;
    std::map<CompentRef, Diag> failed_bindings;

    using FnDefinition = std::variant<parser::ParsentRef, parser::Scope>;

    struct FnBody {
        FnDefinition    definition;
        semantic::LexicalScope environment;
        bool            infer_result;
        Span            location{};
    };

    std::map<CompentRef, FnBody> pending_fns;
    std::set<CompentRef> inferring_fns;

    Status complete_fn(CompentRef id);
    CompentRef scalar_expression(ScalarIntrinsic op, CompentRef result, EntRef lhs, EntRef rhs, Span span);
    Result<CompentRef> scalar_operator(std::string_view op, EntRef lhs, EntRef rhs, Span span,
                                      ScalarIntrinsic comptime, CompentRef result);
    Result<CompentRef> fn_from_proto(const FnProto& proto, FnDefinition definition,
                                    const semantic::LexicalScope& env, Span span);
    Status elaborate_fn_body(CompentRef id, const FnBody& body);

    Result<CompentRef> elaborate_mod(parser::ParsentRef ref, Span span, const semantic::LexicalScope& env);
    Result<FnExport> elaborate_export(const parser::Export& control, const semantic::LexicalScope& env);

    Result<CompentRef> complete_binding(CompentRef slot, Span where);

    Result<CompentRef> elaborate_path(const parser::Path& path, const semantic::LexicalScope& env,
                                      std::optional<CompentRef> inferred_type = {},
                                      bool direct = false);

    Result<CompentRef> elaborate_dot(parser::ParsentRef ref, const parser::Dot& dot,
                                    const semantic::LexicalScope& env);
    void record_dot_selection(parser::ParsentRef ref, SemanticTrace::DotSelection selection);
    Status elaborate_assignment(const parser::Assignment& assign, const semantic::LexicalScope& env,
                                SemTree& scope, bool temporary, bool yields_value = false);
    Result<CompentRef> assignment_value(const parser::Assignment& assign,
                                        const semantic::LexicalScope& env, bool temporary);
    Result<CompentRef> elaborate_constexpr(parser::ParsentRef ref, const semantic::LexicalScope& env);
    Result<CompentRef> constexpr_comparison(const parser::Binary& binary,
                                            const semantic::LexicalScope& env);
    void declare_region(SemTree& scope, EntRef region, std::optional<EntRef> initial,
                        bool use_defaults = true);
    void finish_fields(SemTree& program, EntRef place, std::optional<EntRef> initial);
    Result<CompentRef> elaborate_struct(const parser::Struct& syntax, semantic::LexicalScope& local, Span span);
    Result<CompentRef> elaborate_union(const parser::Union& syntax, semantic::LexicalScope& local, Span span);
    Result<CompentRef> elaborate_struct_init(const parser::BracedInit& syntax,
                                              const semantic::LexicalScope& env, CompentRef type);
    Result<CompentRef> elaborate_union_init(const parser::BracedInit& syntax, CompentRef type);
    Result<CompentRef> elaborate_instance(const parser::BracedInit& syntax,
                                           const semantic::LexicalScope& env, CompentRef type);
    Result<CompentRef> elaborate_braced_init(const parser::BracedInit& syntax,
                                             const semantic::LexicalScope&    env,
                                             std::optional<CompentRef> expected = {});

    Result<EntRef> resolve_compent(parser::ParsentRef ref, const semantic::LexicalScope& env);
    struct TupleExpansion {
        std::vector<EntRef> parts;
        Bindings members;
    };
    void record_list_expansion(parser::ParsentRef ref, std::size_t count, const Bindings& members,
                               std::optional<CompentRef> runtime_type = {});
    Result<std::optional<TupleExpansion>> expand_tuple(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                                       SemTree& program, bool allow_type = false);
    EntRef stage_value(EntRef value, SemTree& program);
    EntRef stage_pattern_subject(EntRef value, CompentRef type, SemTree& program);

    Result<CompentRef> elaborate_literal(const parser::Literal& literal, Span span,
                                         std::optional<CompentRef> expected = {});

    Result<CompentRef> elaborate_character(const parser::CharacterLiteral& literal, Span span);
    Result<CompentRef> elaborate_string(const parser::StringLiteral& literal, Span span);
    Result<CompentRef> elaborate_bar_list(parser::ParsentRef ref, const parser::BarList& syntax,
                                            const semantic::LexicalScope& env);
    Result<CompentRef> elaborate_or(std::span<const EntRef> operands, Span location);
    Result<CompentRef> elaborate_type_expression(const parser::Type& syntax, const semantic::LexicalScope& env, Span span);
    Result<CompentRef> elaborate_pointer(const parser::Pointer& syntax, const semantic::LexicalScope& env);

    EntRef read_value(EntRef use);
    Diag type_mismatch(Span span, std::string message, CompentRef expected, CompentRef actual,
                       DiagId code = DiagId::invalid_operation) const;

    enum class Access { normal, raw, direct, binding_name };
    enum class Admission { unowned, constructed_here };

    bool is_form_instantiation(Span range) const;
    void record(Span range, CompentRef compent, OccurrenceRole role,
                std::optional<Span> declaration = {}, bool colorable = true) const;
    void record_type_path(Span range, CompentRef type, const semantic::LexicalScope& env) const;
    Result<CompentRef> eval_constant(EntRef value);
    EvaluationResult<CompentRef> evaluate_value(EntRef value);

    Result<CompentRef> interpret(CompentRef id, Span span, Access access,
                                 const semantic::LexicalScope* env,
                                 std::optional<OccurrenceRole> role = {},
                                 std::optional<Span> declaration = {});

    Result<CompentRef> resolve_name(CompentRef id, Span span, const semantic::LexicalScope* env = nullptr);
    const parser::Name* retained_binding(const parser::Declaration& decl,
                                         const semantic::LexicalScope& env) const;
    CompentRef make_retained_binding(const parser::Declaration& decl, const parser::Name& source_name);

    Result<CompentRef> elaborate_constscope(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                              Access access);
    Result<CompentRef> elaborate_scope(const parser::Scope& block, semantic::LexicalScope& local, Span span,
                                         bool* constructed_region);
    Result<CompentRef> force_constscope(CompentRef id, Span span);

    Result<CompentRef> elaborate_type(parser::ParsentRef ref, const semantic::LexicalScope& env);
    Result<CompentRef> elaborate_constraint(parser::ParsentRef ref, const semantic::LexicalScope& env);
    Result<CompentRef> as_constraint(EntRef compent);
    Result<bool> matches_constraint(EntRef target, CompentRef constraint,
                                    ConceptMembers* evidence = nullptr);
    Result<bool> test_concept_form(CompentRef form, EntRef argument, ConceptMembers* evidence);
    struct ConceptCheck {
        bool satisfied;
        ConceptMembers members;
    };
    using ConceptOperand = std::variant<EntRef, semantic::UnavailableReference>;
    Result<ConceptCheck> check_concept(CompentRef id, Span span, bool collect_members,
                                      std::optional<EntRef> subject = {});
    Result<CompentRef> elaborate_concept(parser::ParsentRef ref, const parser::Concept& syntax,
                                         const semantic::LexicalScope& env);
    Status prepare_concept_setup(const parser::Concept::Setup& setup, semantic::LexicalScope& local);
    Result<bool> check_requirements(const Concept& definition, const parser::Concept& syntax,
                                    semantic::LexicalScope& env, ConceptMembers* members);
    enum class ConceptProbeMode { requirement, structure };
    Result<ConceptOperand> probe_concept_operand(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                                ConceptProbeMode mode, ConceptMembers* members = nullptr);
    Result<CompentRef> evaluate_concept(CompentRef id, Span span);
    std::set<CompentRef> active_concepts;
    struct FormMember {
        Binding binding;
        bool exported{};
        bool constructed_region{};
        bool is_static{};
    };
    struct FormMembers {
        bool space;
        std::vector<FormMember> bindings{};
        std::vector<SpaceStep> initialization{};
    };
    std::optional<parser::ParsentRef> expanding_statement(parser::ParsentRef ref) const;
    Result<FormMembers> expand_form_members(parser::ParsentRef ref, semantic::LexicalScope& env, bool space);
    struct FormExpansion {
        semantic::LexicalScope& caller;
        SemTree& program;
        bool falls_through = true;
        bool ignores_done{};
        std::vector<std::string> published{};
        std::size_t statements{};
        bool transfers_control{};
        FormMembers* members{};
    };
    Result<CompentRef> invoke_form(const Form& form, const std::vector<EntRef>& arguments, Span span,
                                     const ConceptMembers* evidence = nullptr,
                                   const semantic::LexicalScope* caller = nullptr, FormExpansion* expansion = nullptr);

    struct PattCapture {
        parser::Name name;
        EntRef       value;
        std::shared_ptr<const parser::Parsent> source;
        bool exported{true};
        std::optional<EntRef> exported_value{};

        EntRef output() const { return exported_value.value_or(value); }
    };
    struct PattMatch {
        bool possible = true;
        std::optional<EntRef> condition;
        std::vector<PattCapture> captures;
    };
    using PattNames = std::map<std::string, Span, std::less<>>;
    PattNames guaranteed_patt_names(CompentRef pattern, bool repeated = false) const;
    enum class PattDomain { entity, value };
    Result<CompentRef> elaborate_patt(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                     std::optional<CompentRef> enumeration = {},
                                     PattDomain domain = PattDomain::entity);
    Result<CompentRef> elaborate_patt(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                     std::optional<CompentRef> enumeration, PattNames& names,
                                     PattDomain domain, bool sum_structure = false);
    Status validate_patt(CompentRef pattern, Span span) const;
    Result<PattMatch> match_patt(CompentRef pattern, EntRef subject, bool runtime = false,
                                       std::optional<CompentRef> variant = {},
                                       std::span<const PattCapture> captures = {}, bool comptime = false);
    Result<CompentRef> apply_patt(const parser::PattApplication& syntax, const semantic::LexicalScope& env,
                                bool runtime = false);
    Status bind_captures(const std::vector<PattCapture>& captures, semantic::LexicalScope& env,
                         Span site, SemTree* program = nullptr, bool mut = false);
    std::optional<CompentRef> infer_form_result(const parser::Form& syntax, const Form& form,
                                               parser::ParsentRef result) const;

    Result<CompentRef> elaborate_compent(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                         Access access             = Access::normal,
                                         bool*  constructed_region = nullptr);

    Result<CompentRef> elaborate_node(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                      Access access, bool* constructed_region);

    Result<CompentRef> call_fn(const parser::Call& call, const semantic::LexicalScope& env, Span span,
                               std::optional<CompentRef> known_callee = {}, bool check_only = false,
                               std::span<const CompentRef> operator_parameters = {},
                               std::optional<CompentRef>* implementation = nullptr,
                               std::optional<EntRef> receiver = {}, std::optional<Span> operator_site = {});
    Result<std::optional<CompentRef>> dispatch_operator(std::string_view op, const parser::Call& call,
        const semantic::LexicalScope& env, Span site, std::optional<EntRef> receiver = {});
    Result<CompentRef> apply_form_for_call(const parser::FormApplication& application, CompentRef callee,
        const parser::Call& call, const semantic::LexicalScope& env, Span span);
    Result<CompentRef> select_overload(const Symbol& symbol, const semantic::LexicalScope& env, Span span,
        const std::function<Result<CompentRef>(Elaborator&, EntRef, bool)>& attempt);
    Status add_overload(Symbol& symbol, EntRef candidate);
    Result<CompentRef> extend_overload(std::optional<CompentRef> previous,
        std::span<const EntRef> candidates, Span site);
    Result<std::vector<EntRef>> overload_inputs(parser::ParsentRef target, const semantic::LexicalScope& env);
    Status bind_overload(const parser::Declaration& decl, semantic::LexicalScope& env);
    struct OperatorSignature {
        std::string operation;
        std::vector<parser::Parameter> parameters;
    };
    Result<OperatorSignature> operator_signature(parser::ParsentRef pattern) const;
    bool has_callable_binding(const parser::Declaration& decl, const semantic::LexicalScope& env);
    void record_overload(Span head, CompentRef symbol, CompentRef selected, bool function,
                         std::optional<CompentRef> implementation = {});
    Status register_operator(const parser::Declaration& decl, semantic::LexicalScope& env,
                             Space* exports = nullptr);
    Status import_operators(const Bindings& entries, semantic::LexicalScope& env, Span site,
                            Bindings* exports = nullptr);
    Result<std::vector<parser::ParsentRef>> route_argument(std::vector<parser::ParsentRef> inputs,
        parser::ParsentRef inserted, Span span, std::span<const std::size_t> inferred,
        std::span<const std::size_t> external, std::span<const std::optional<CompentRef>> defaults);

    Result<CompentRef> elaborate_form(parser::ParsentRef ref, const semantic::LexicalScope& env);

    Result<CompentRef> apply_form_arguments(const Form& form,
        std::span<const parser::ParsentRef> inputs, const semantic::LexicalScope& env, Span span,
        FormExpansion* expansion = nullptr, bool check_only = false);
    Result<CompentRef> apply_inferred_form(const Form& form,
        std::span<const parser::ParsentRef> inputs, const semantic::LexicalScope& env, Span span,
        FormExpansion* expansion, const parser::Call* call = nullptr, bool check_only = false,
        std::span<const CompentRef> operator_parameters = {});
    Result<CompentRef> apply_form(const parser::FormApplication& application,
                                 const semantic::LexicalScope& env, Span span,
                                 bool* constructed_region, std::optional<CompentRef> known_callee = {},
                                 FormExpansion* expansion = nullptr, bool check_only = false);

    Result<CompentRef> run_form(const FormBody& body, const std::vector<EntRef>& arguments, Span span,
                                const ConceptMembers* evidence, const semantic::LexicalScope* caller, FormExpansion* expansion);

    Result<CompentRef> conditional(const parser::Conditional& syntax, const semantic::LexicalScope& env,
                                   Span span, std::optional<CompentRef> expected = {});

    Status bind_exit_label(semantic::ExitTarget& target, std::optional<parser::ParsentRef> label,
                           const semantic::LexicalScope& env);
    Result<semantic::ExitTarget*> find_exit_label(parser::ParsentRef label, const semantic::LexicalScope& env,
                                                  bool comptime = false);
    Result<CompentRef> elaborate_exit(const parser::Exit& syntax, const semantic::LexicalScope& env,
                                      Span span);

    Result<CompentRef> elaborate_while(const parser::While& syntax, const semantic::LexicalScope& env,
                                       Span span);

    Result<CompentRef> apply_lexical(const LexicalMatcher& matcher, EntRef argument,
                                    const semantic::LexicalScope& env);
    Result<CompentRef> elaborate_lexical_pattern(const parser::LexicalPattern& pattern,
        const semantic::LexicalScope& env);
    Result<CompentRef> external_application(const parser::ExternalApplication& application,
        const semantic::LexicalScope& env, Span span, bool* constructed_region);
    Result<CompentRef> match_lexical(const LexicalMatcher& pattern,
        std::span<const parser::Lexeme> input, const semantic::LexicalScope& env, Span span,
        std::size_t& consumed);
    Result<CompentRef> redirect_scope(const parser::RedirectScope& redirect,
        const semantic::LexicalScope& env, Span span);
    Result<CompentRef> logical_not(const parser::LogicalNot& syntax, const semantic::LexicalScope& env,
                                   Span span);

    Result<CompentRef> unary_expression(const parser::Unary& syntax, const semantic::LexicalScope& env,
                                         Span span);
    Result<CompentRef> update(EntRef target, EntRef operand, BinaryOp op, bool old_value, Span span);
    Result<CompentRef> elaborate_update(const parser::Update& syntax, const semantic::LexicalScope& env,
                                         Span span);
    Result<CompentRef> binary_expression(const parser::Binary& syntax, const semantic::LexicalScope& env,
                                             bool fold_literals = false);

    Result<CompentRef> region(const parser::Let& syntax, const semantic::LexicalScope& env, Span span,
                              bool* constructed_region);

    Result<CompentRef> elaborate_array(parser::ParsentRef ref, const semantic::LexicalScope& env);
    Result<CompentRef> elaborate_array_init(const parser::ArrayInit& syntax,
                                            const semantic::LexicalScope& env, Span span,
                                            std::optional<CompentRef> expected = {});

    Result<CompentRef> elaborate_slice(const parser::Slice& syntax, const semantic::LexicalScope& env,
                                        Span span);
    Result<CompentRef> elaborate_indirect(const parser::Indirect& syntax, const semantic::LexicalScope& env,
                                           Span span);
    Result<CompentRef> elaborate_tuple(const parser::Tuple& syntax, const semantic::LexicalScope& env,
                                       std::optional<CompentRef> expected = {});

    Result<CompentRef> elaborate_fn(const parser::Fn& syntax, const semantic::LexicalScope& env, Span span,
                                    bool defer_body = false);

    enum class Construction { form, constscope };
    enum class ConstructUse { binding, result, effect, condition };

    struct ConstructionExit {
        std::optional<ExitId> destination{};
        ExitKind kind{ExitKind::done};
    };
    struct Constructed {
        CompentRef compent;
        std::optional<ConstructionExit> exit{};
    };

    struct ConstructionFrame {
        semantic::LexicalScope& scope;
        Construction mode;
        std::vector<EntRef> regions;
        std::vector<std::pair<EntRef, Span>> region_warnings;
        FormExpansion* expansion{};
    };

    Result<Constructed> construct(const parser::Scope& block, semantic::LexicalScope& local, Span span,
                                   Construction mode, ConstructUse tail_use = ConstructUse::result,
                                   bool* ignores_done = nullptr, FormExpansion* expansion = nullptr);
    Result<Constructed> construct_expression(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                              Construction mode, ConstructUse use);
    std::vector<semantic::LexicalScope*> construction_scopes;
    std::set<std::size_t> warned_loop_limits;
    semantic::LexicalScope& construction_binding_scope(
        const parser::Declaration& declaration, semantic::LexicalScope& local);
    Result<Constructed> construct_loop(const parser::While& loop,
        const semantic::LexicalScope& env, Span span, ConstructUse position);
    Result<Constructed> construct_conditional(const parser::Conditional& condition,
                                               const semantic::LexicalScope& env, Span span, ConstructUse use);
    Result<Constructed> complete_construction_value(EntRef value, ConstructUse use,
                                                     bool may_defer);
    void admit_form_regions(ConstructionFrame& frame, EntRef value);
    Status emit_form_statement(ConstructionFrame& frame, EntRef value);
    Result<Constructed> execute_construction_block(const parser::Scope& block, ConstructionFrame& frame,
                                                   Span span, ConstructUse tail_use);
    Result<CompentRef> construct_assignment(const parser::Assignment& assignment, const semantic::LexicalScope& env,
                                            Span span, ConstructUse use);

    Result<CompentRef> select_space(const parser::SpaceSelection& selection, const semantic::LexicalScope& env);
    Result<CompentRef> select_members(CompentRef base, std::span<const parser::Name> names,
                                     const semantic::LexicalScope& env, bool direct = true);
    Status import(const parser::Import& item, semantic::LexicalScope& local, Space* exports = nullptr,
                  SemTree* program = nullptr);
    void admit_space(const Space& value, SemTree& program);
    Status admit_artifact_region(EntRef region);
    Status promote_static_region(EntRef region, bool on_admission = false);
    bool adopt_region(CompentRef id);
    bool region_adopted(CompentRef id) const;
    void release_region(CompentRef id);
    std::set<CompentRef> needed_local_regions(const SemTree& program,
                                             std::span<const EntRef> candidates, bool include_local = false) const;

    Result<CompentRef> construct_variant(CompentRef id, const parser::Call& call,
                                          const semantic::LexicalScope& env, Span span);
    Result<CompentRef> elaborate_value_match(const parser::Match& syntax, EntRef value,
                                              const semantic::LexicalScope& env, Span span,
                                              std::optional<CompentRef> expected);
    Result<Constructed> construct_match(const parser::Match& syntax, const semantic::LexicalScope& env,
                                        Span span, ConstructUse position, bool may_defer_value = false);
    Result<CompentRef> elaborate_match(const parser::Match& syntax, const semantic::LexicalScope& env,
                                        Span span, std::optional<CompentRef> expected = {});
    Result<CompentRef> elaborate_enum(const parser::Enum& syntax, const semantic::LexicalScope& env, Span span);
    Result<CompentRef> elaborate_enum_init(const parser::BracedInit& syntax,
                                           const semantic::LexicalScope& env, CompentRef type);
    Result<CompentRef> initialize_variant(CompentRef id, parser::ParsentRef payload,
                                           const semantic::LexicalScope& env);
    EntRef variant_test(EntRef subject, const EnumVariant& variant);
    EntRef variant_payload(EntRef subject, const EnumVariant& variant);
    Result<EntRef> inject_sum(EntRef value, CompentRef sum);
    Result<EntRef> runtime_sum_value(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                     CompentRef sum);
    Result<std::vector<CompentRef>> elaborate_regions(const parser::Scope& block,
                                                      semantic::LexicalScope& local, Span span,
                                                      std::vector<CompentRef>* static_regions);

    bool member_visible(const Binding& binding, Span use) const;
    bool field_visible(const Bindings& members, CompentRef field, Span use) const;
    const Binding* lookup_member(CompentRef parent, std::string_view name, Span use,
                                 const semantic::LexicalScope* env = nullptr) const;
    Diag missing_member(CompentRef owner, const parser::Name& name,
                        const semantic::LexicalScope* env = nullptr) const;
    static Diag unavailable_member(Diag diagnostic, const semantic::LexicalScope& env);

    Status check_constraint(const std::optional<parser::BindingConstraint>& constraint,
                            CompentRef target, const semantic::LexicalScope& env);
    Result<parser::Declaration> resolve_binding(const parser::Declaration& decl,
                                                const semantic::LexicalScope& env);
    Status establish_binding(const parser::Declaration& decl, CompentRef target,
                             semantic::LexicalScope& env, bool unbind = false,
                             std::optional<Span> capture_origin = {}, bool implicit_capture = false,
                             bool intentional_replacement = false);
    Result<std::optional<EntRef>> declaration(const parser::Declaration& decl, semantic::LexicalScope& env,
                                              Admission admission = Admission::unowned);

public:
    Result<CompentRef> space(const parser::Scope& block, semantic::LexicalScope& local, Span span,
                             bool file_scope = false, std::vector<Diag>* diagnostics = nullptr);

    Elaborator(std::shared_ptr<const parser::Parsent> input, Compctx& ctx, SemanticTrace* trace,
               const Sources* sources, const semantic::LexicalScope& builtins, std::vector<Diag>* warnings,
               std::vector<FnExport>& native_exports, parser::Parsent* fragments = nullptr, bool loading_prelude = false)
        : parsent(*input), source(std::move(input)), fragments(fragments), ctx(ctx), trace(trace),
          sources(sources), builtins(builtins), warnings(warnings), native_exports(native_exports),
          loading_prelude(loading_prelude) {}

    Result<SemTree> body(const parser::Scope& block, semantic::LexicalScope& env,
                         std::vector<Diag>* diagnostics = nullptr,
                         std::optional<CompentRef> expected = {},
                         std::optional<CompentRef>* scoped_compent = nullptr,
                         const std::function<Status(parser::ParsentRef, const semantic::LexicalScope&, SemTree&)>& expand = {});

private:
    Result<EntRef> runtime_value(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                 std::optional<CompentRef> expected = {});
};
} // namespace islang
