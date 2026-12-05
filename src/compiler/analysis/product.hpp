#pragma once
#include "compiler/syntax/astnode.hpp"
#include <iosfwd>

namespace islang {
class Compctx;
struct Form;

namespace analysis {
struct Product {
    std::string_view kind;
    unsigned         order;
    std::vector<std::string_view> variants{};
};

// Infer a form's eventual construction kind without applying the form.
std::optional<Product> form_product(const Form& form, const Compctx& ctx);
std::optional<Product> form_product(const parser::Parsent& source, const parser::Form& form);
void write_product(std::ostream& out, const Product& product);
}
}
