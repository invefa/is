#pragma once
#include "compiler/syntax/astnode.hpp"

namespace islang {
class Compctx;
struct Form;

namespace analysis {
struct Product {
    std::string_view kind;
    unsigned         order;
};

// Infer a form's eventual construction kind without applying the form.
std::optional<Product> form_product(const Form& form, const Compctx& ctx);
std::optional<Product> form_product(const parser::Parsent& source, const parser::Form& form);
}
}
