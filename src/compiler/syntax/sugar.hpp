#pragma once
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace islang::parser {
enum class Sugar {
    field_owner_omission, let_type_omission, use_constraint_omission, field_access,
    named_entity,
    anonymous_constructor_form,
    named_region,
    const_binding,
    binding_list,
    scoped_binding,
    postposed_binding,
    inferred_binding_name,
    wildcard_selection,
    implicit_subject,
    field_initializer,
    field_declaration,
    inline_type_binding,
    parameter_groups,
    argument_groups,
    array_groups,
    array_reversal,
    operator_reversal,
    wrapper_call,
    reversed_form_call,
    form_type_omission,
    fn_expression_body,
    form_expression_body,
    unbraced_if_arm,
    control_label_prefix,
    slice_start_omission,
    export_shorthand,
    bare_let,
    numeric_suffix_omission,
    numeric_separator,
    fn_result_omission,
    form_result_omission,
    constructor_type_omission,
    pattern_capture_omission,
    array_initializer_colon,
    enum_variant_declaration,
    visibility_block,
    enum_variant_call,
    member_expansion,
    boundary_expansion,
    positional_initializer,
    external_application,
    match_pattern_omission,
};
using Sugars = std::set<Sugar>;

inline constexpr std::pair<Sugar, std::string_view> sugar_names[]{
    {Sugar::field_owner_omission, "field_owner_omission"},
    {Sugar::let_type_omission, "let_type_omission"},
    {Sugar::use_constraint_omission, "use_constraint_omission"},
    {Sugar::field_access, "field_access"},
    {Sugar::named_entity, "named_entity"},
    {Sugar::anonymous_constructor_form, "anonymous_constructor_form"},
    {Sugar::named_region, "named_region"},
    {Sugar::const_binding, "const_binding"},
    {Sugar::binding_list, "binding_list"},
    {Sugar::scoped_binding, "scoped_binding"},
    {Sugar::postposed_binding, "postposed_binding"},
    {Sugar::inferred_binding_name, "inferred_binding_name"},
    {Sugar::wildcard_selection, "wildcard_selection"},
    {Sugar::implicit_subject, "implicit_subject"},
    {Sugar::field_initializer, "field_initializer"},
    {Sugar::field_declaration, "field_declaration"},
    {Sugar::inline_type_binding, "inline_type_binding"},
    {Sugar::parameter_groups, "parameter_groups"},
    {Sugar::argument_groups, "argument_groups"},
    {Sugar::array_groups, "array_groups"},
    {Sugar::array_reversal, "array_reversal"},
    {Sugar::operator_reversal, "operator_reversal"},
    {Sugar::wrapper_call, "wrapper_call"},
    {Sugar::reversed_form_call, "reversed_form_call"},
    {Sugar::form_type_omission, "form_type_omission"},
    {Sugar::fn_expression_body, "fn_expression_body"},
    {Sugar::form_expression_body, "form_expression_body"},
    {Sugar::unbraced_if_arm, "unbraced_if_arm"},
    {Sugar::control_label_prefix, "control_label_prefix"},
    {Sugar::slice_start_omission, "slice_start_omission"},
    {Sugar::export_shorthand, "export_shorthand"},
    {Sugar::bare_let, "bare_let"},
    {Sugar::numeric_suffix_omission, "numeric_suffix_omission"},
    {Sugar::numeric_separator, "numeric_separator"},
    {Sugar::fn_result_omission, "fn_result_omission"},
    {Sugar::form_result_omission, "form_result_omission"},
    {Sugar::constructor_type_omission, "constructor_type_omission"},
    {Sugar::pattern_capture_omission, "pattern_capture_omission"},
    {Sugar::array_initializer_colon, "array_initializer_colon"},
    {Sugar::enum_variant_declaration, "enum_variant_declaration"},
    {Sugar::visibility_block, "visibility_block"},
    {Sugar::enum_variant_call, "enum_variant_call"},
    {Sugar::member_expansion, "member_expansion"},
    {Sugar::boundary_expansion, "boundary_expansion"},
    {Sugar::positional_initializer, "positional_initializer"},
    {Sugar::external_application, "external_application"},
    {Sugar::match_pattern_omission, "match_pattern_omission"},
};

constexpr std::optional<Sugar> find_sugar(std::string_view spelling) {
    for (const auto& [sugar, name] : sugar_names)
        if (spelling == name)
            return sugar;
    return {};
}

constexpr std::string_view sugar_name(Sugar sugar) {
    for (const auto& [value, spelling] : sugar_names)
        if (value == sugar)
            return spelling;
    return {};
}

enum class FileMode { script, module };

struct FileControls {
    std::optional<FileMode> isprim;
    Sugars                  sugars;
    bool                    restricted{};
    bool                    legacy_pattern{};
};
} // namespace islang::parser
