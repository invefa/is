#pragma once
#include "parser.hpp"
#include "compiler/lexer/lexer.hpp"

namespace islang::parser {
class Parser {
    struct Boundary {
        std::size_t depth;
        std::optional<std::size_t> angle_end;
        bool operator==(const Boundary&) const = default;
    };

    const std::vector<Token>& tokens;
    std::size_t               index{};
    Token                     token;
    std::size_t               end{};
    Parsent&                  parsent;
    std::vector<std::optional<std::size_t>> angle_closes;
    std::vector<std::size_t> group_closes;
    std::vector<std::size_t>               group_depths;
    struct LexicalBoundary {
        std::size_t end;
        std::string_view expected{};
    };
    std::vector<std::optional<LexicalBoundary>> lexical_bounds;
    std::optional<std::size_t>            angle_end;
    std::optional<Boundary>               bar_boundary;
    bool*                                constructor_subject_used{};
    std::vector<Statement>*              expression_bindings{};
    std::optional<Boundary>              requirement_boundary;
    std::optional<Boundary>              concept_link_boundary;
    bool*                                concept_subject{};
    std::optional<Boundary>              exit_label_boundary;
    std::optional<Boundary>              pattern_form_result;
    std::vector<Diag>*                    analysis_errors{};
    FileControls                          controls;
    bool                                  allow_unowned_region{};
    std::optional<LoopLimit> loop_limit;
    Result<LoopLimit> parse_loop_limit();
    bool                                  allow_external{true};
    std::optional<ParsentRef>             root_label;
    std::vector<Diag>                      sugar_errors;

    using FormGroups = std::vector<std::vector<FormParameter>>;

    void advance();
    bool take(std::string_view text);
    Diag expected(std::string text) const;
    std::string found_token() const;
    Status terminate_statement(std::string_view description);
    Span previous() const;
    ParsentRef node(std::size_t begin, AstNodeAs form, std::vector<Span> operators = {},
                    std::optional<std::size_t> body_start = {});
    void use_sugar(Sugar sugar, Span span);
    Result<Name> name();
    Result<Name> binding_name();
    bool computed_binding(std::size_t start) const;
    Name take_name();
    bool is_name(const Token& token) const;
    bool is_patt_keyword(std::string_view word) const;
    void recover_statement(std::size_t start);

    Result<ParsentRef> primary(bool allow_struct_init = true);
    Result<ParsentRef> bar_list(Span open);
    Boundary boundary() const { return {group_depths[index], angle_end}; }
    bool closes_bar_list() const { return token.text == "|" && bar_boundary == boundary(); }
    Result<ParsentRef> postfix(bool allow_struct_init = true);
    Result<ParsentRef> expression(int minimum = 1, bool allow_struct_init = true,
                                  bool allow_assignment = true);
    ParsentRef apply_unary(Token op, ParsentRef operand, std::size_t begin, bool prefix,
                           std::vector<Span> operators, bool writable_address = false);
    bool take_address_mut(Token op, std::vector<Span>& operators);
    static bool is_update(std::string_view op);
    static bool is_prefix(std::string_view op);
    static bool is_postfix(std::string_view op);
    Token statement_operator() const;
    void consume(Token op);
    static bool assignment(std::string_view op);
    Result<Assignment> parse_assignment(ParsentRef lhs, Token op, bool allow_struct_init = true);
    Result<ParsentRef> dot(ParsentRef lhs, std::size_t begin, Span op);
    bool pointer_suffix() const;
    ParsentRef make_pointer(ParsentRef target, std::size_t begin, std::vector<Span> operators);

    Result<ParsentRef> select_space(ParsentRef base, Span op);
    Result<ParsentRef> qualify(ParsentRef base);
    Result<ParsentRef> path(bool builtin = false);
    Result<ParsentRef> parse_mod(std::size_t begin);
    Result<std::optional<Name>> referenced_name(ParsentRef ref) const;

    Result<ParsentRef> control_label();
    Result<ParsentRef> exit_label();
    bool exit_value_follows() const;
    bool ignored_label(std::optional<ParsentRef> label) const;
    bool starts_control_label(std::size_t offset = 0) const;
    std::optional<std::size_t> labeled_block_open(std::size_t offset = 0) const;
    bool labeled_block(std::size_t offset = 0) const { return labeled_block_open(offset).has_value(); }
    Result<ParsentRef> scope_block(std::size_t begin, std::optional<ParsentRef> label = {});
    Result<Scope> block(bool braced, bool members = false,
                        std::vector<Diag>* diagnostics = nullptr, bool form_exports = false,
                        MemberSyntax member_syntax = MemberSyntax::ordinary);
    Result<ParsentRef> parse_const(std::size_t begin, bool allow_struct_init = true);
    Result<ParsentRef> parse_match(std::size_t begin, Span keyword);
    Result<ParsentRef> parse_concept(std::size_t begin, Span keyword);
    Result<ParsentRef> parse_patt(bool match_arm = false);
    Result<ParsentRef> lexical_pattern(Token keyword);
    bool lexical_escape(std::size_t position) const;
    LexicalBoundary lexical_boundary(std::size_t start) const;
    Result<ParsentRef> lexical_input();
    bool starts_external(ParsentRef callee) const;
    Result<ParsentRef> external_application(ParsentRef callee, std::size_t begin);
    Result<ParsentRef> pattern_item(bool match_arm, bool type_suffix = true,
                                    bool before_fn_body = false);
    Result<ParsentRef> pattern_type_suffix(ParsentRef base, bool match_arm,
                                          std::optional<Span>* writable = nullptr);
    Result<ParsentRef> pattern_expr(int minimum = 1);
    bool tuple_pattern_components() const;
    bool take_unordered_pattern();
    Result<ParsentRef> pattern_atom(bool match_arm, bool before_fn_body = false);
    Result<ParsentRef> pattern_signature(std::size_t begin, bool form);
    Result<ParsentRef> pattern_concept(std::size_t begin);
    Result<ParsentRef> pattern_sequence(std::size_t begin, PattTerm term, bool match_arm,
                                       std::optional<Span> sum_open = {});
    Result<ParsentRef> pattern_bindings(std::size_t begin, Kind kind, std::string_view close);
    Result<ParsentRef> pattern_initializers(std::size_t begin, ParsentRef type, bool match_arm);
    Result<ParsentRef> parse_control(std::size_t begin, bool is_while);
    Result<ParsentRef> parse_exit(std::size_t begin, ExitKind kind);

    void pair_angles();
    bool starts_right_shift(std::size_t i, std::size_t depth) const;
    Result<ParsentRef> function_operand();
    Result<ParsentRef> type_operand();
    std::optional<ParsentRef> category_constraint(bool before_form_body = false,
                                                  bool inside_pattern = false);
    Result<ParsentRef> constraint_operand(bool before_form_body = false);
    static bool entity_constructor(std::string_view keyword);
    Result<ParsentRef> parse_constructor(Token keyword, bool* block_body = nullptr,
                                         bool allow_struct_init = true);
    Result<ParsentRef> parse_fn(std::size_t begin, bool* block_body = nullptr);
    bool fn_has_names(const Fn& signature) const;
    Result<FormGroups> form_parameters(bool default_type = false);
    ParsentRef nest_form(std::size_t begin, FormGroups groups, std::optional<ParsentRef> result,
                         std::variant<ParsentRef, Scope> body, std::vector<Span> operators = {},
                         std::optional<std::size_t> body_start = {}, bool expanding = false);
    Result<ParsentRef> parse_form(std::size_t begin, bool* block_body = nullptr,
                                  std::optional<Span> expansion_marker = {});
    std::optional<ParsentRef> try_form_application(ParsentRef callee, std::size_t begin,
                                                  std::optional<ParsentRef> first = {},
                                                  std::vector<Span> operators = {}, bool explicit_expansion = false);
    Result<ParsentRef> parse_call(ParsentRef callee, std::size_t begin,
                                  std::optional<ParsentRef> first = {},
                                  std::vector<Span> operators = {});
    void append_argument(std::vector<ParsentRef>& arguments, ParsentRef argument,
                         std::optional<ParsentRef>& first) const;
    static void prepend_argument(std::vector<ParsentRef>& arguments, std::optional<ParsentRef>& first);
    Result<ParsentRef> parse_call_sugar(ParsentRef first, std::size_t begin);

    Result<TuplePart> tuple_part();
    Result<ParsentRef> parse_container(std::size_t begin, bool space);
    Result<ParsentRef> parse_struct(std::size_t begin);
    Result<ParsentRef> parse_enum(std::size_t begin);
    ParsentRef implicit_subject(std::size_t at);
    Result<ParsentRef> parse_subscript(ParsentRef base, std::size_t begin, Span open,
                                        std::optional<Span> reversal = {});
    bool starts_binding() const;
    Result<ParsentRef> parse_braced_init(ParsentRef type, std::size_t begin, Span open);
    Result<ParsentRef> initializer(ParsentRef type, std::size_t begin, Span open,
                                   const bool& uses_subject);

    Result<bool> statement(Scope& body, bool braced, bool members, bool operand = false);
    struct VisibilityPrefix {
        std::optional<bool> exported{};
        bool injected{};
    };
    Result<bool> statement(Scope& body, bool braced, bool members, bool operand,
                           VisibilityPrefix visibility);
    Result<bool> prefixed_statement(Scope& body, bool braced, bool members, bool operand,
                                    VisibilityPrefix visibility);
    Result<bool> statement_contents(Scope& body, bool braced, bool members, bool operand,
                                    VisibilityPrefix visibility);
    Result<bool> enum_variant(Scope& body, bool exported);
    Result<ParsentRef> postposed_operand(Scope& parsed);
    Result<ParsentRef> region_form(std::size_t begin);
    Result<ParsentRef> region_after_name(std::size_t begin, bool mut, Scope* enclosing = nullptr);
    Status single_statement_scope(Scope& body, std::size_t first, std::size_t begin,
                                  bool exported, bool operand, bool demand_regions = false);
    ParsentRef kind_term(std::string spelling, std::size_t position);
    BindingConstraint binding_kind(std::string spelling, std::size_t position);
    Result<BindingConstraint> binding_constraint();
    Status declaration_list(Scope& body, bool regions, bool implicit_fields, bool exported = false,
                            bool is_static = false, std::optional<std::size_t> binding_begin = {},
                            bool operand = false, bool injected = false);
    Status finish_binding(Scope& body, std::size_t first, std::size_t start, bool exported,
                          bool operand, bool demand_regions = false);
    Result<bool> postposed_region(Scope& body, std::size_t first, std::size_t start, bool operand,
                                  bool exported, bool injected);

    bool starts_control(std::string_view control) const;
    Status close_control(bool closed, bool assignment);
    Status file_control(bool& has_sugars);
    Status export_control(Scope& body);
    Status allow_control();
    Status control_line(bool closed, std::size_t start) const;

public:
    Parser(const std::vector<Token>& input, Parsent& storage);
    Result<Scope> run(std::vector<Diag>* diagnostics, FileControls* file);
    Result<ParsentRef> fragment(std::size_t& consumed, Fragment kind, bool nested);
};
} // namespace islang::parser
