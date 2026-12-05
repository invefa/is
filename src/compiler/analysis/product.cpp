#include "product.hpp"
#include "json.hpp"
#include "compiler/compctx.hpp"
#include <map>

namespace islang::analysis {
namespace {
std::string_view constructor_kind(std::string_view kind) {
    for (auto name : {"struct", "enum", "union", "tuple", "array", "fn", "fntype", "fnproto",
                      "region", "space", "constscope", "concept", "pattern"})
        if (kind == name)
            return kind;
    return {};
}

class Products {
    const Compctx* ctx;

    using Known = std::map<std::string_view, std::optional<Product>>;

    static std::string_view spelling(const parser::Parsent& source,
                                     std::optional<parser::ParsentRef> ref) {
        if (!ref)
            return {};
        if (auto kind = kind_reference(source, *ref))
            return kind_spelling(*kind);
        return {};
    }

    std::optional<Product> captured(const Binding& binding, unsigned depth) const {
        auto id = binding.target;
        for (auto left = depth; left > 0; --left) {
            const auto& compent = (*ctx)[id];
            if (auto form = std::get_if<Form>(&compent))
                return resolve(*form, left - 1);
            if (has_type<Struct>(compent)) return Product{"struct", 0};
            if (const auto* enumeration = type_if<Enum>(&compent)) {
                Product product{"enum", 0};
                for (const auto& member : enumeration->members)
                    product.variants.push_back(member.name);
                return product;
            }
            if (has_type<Union>(compent))  return Product{"union", 0};
            if (has_type<Tuple>(compent))  return Product{"tuple", 0};
            if (has_type<Array>(compent))  return Product{"array", 0};
            if (has_type<Nominal>(compent))   return Product{"type", 0};
            if (std::holds_alternative<Fn>(compent))     return Product{"fn", 0};
            auto name = std::get_if<Name>(&compent);
            if (!name || !name->target)
                break;
            id = *name->target;
        }
        return {};
    }

    std::optional<Product> expression(const parser::Parsent& source, parser::ParsentRef ref,
                                       const Bindings& captures, const Known& local,
                                       unsigned depth, bool expects_type = false) const {
        if (!depth)
            return {};
        const auto& node = source[ref].as;
        if (auto form = std::get_if<parser::Form>(&node))
            return definition(source, *form, captures, local, depth - 1);
        if (auto group = std::get_if<parser::Group>(&node); group && group->inner)
            return expression(source, *group->inner, captures, local, depth - 1, expects_type);
        if (auto name = std::get_if<parser::Name>(&node)) {
            if (auto binding = local.find(name->text); binding != local.end())
                return binding->second;
            if (auto binding = ctx ? find_binding(captures, name->text) : nullptr)
                return captured(*binding, depth - 1);
            return {};
        }
        if (std::holds_alternative<parser::Concept>(node)) return Product{"concept", 0};
        if (std::holds_alternative<parser::PattExpression>(node)) return Product{"pattern", 0};
        if (std::holds_alternative<parser::Struct>(node))     return Product{"struct", 0};
        if (const auto* enumeration = std::get_if<parser::Enum>(&node)) {
            Product product{"enum", 0};
            for (const auto& item : enumeration->body.statements)
                if (const auto* declaration = std::get_if<parser::Declaration>(&item);
                    declaration && declaration->label)
                    product.variants.push_back(declaration->label->text);
            return product;
        }
        if (std::holds_alternative<parser::Union>(node))      return Product{"union", 0};
        if (std::holds_alternative<parser::Tuple>(node))      return Product{"tuple", 0};
        if (expects_type && std::holds_alternative<parser::Subscript>(node))
            return Product{"array", 0};
        if (std::holds_alternative<parser::Type>(node))       return Product{"type", 0};
        if (std::holds_alternative<parser::Space>(node))      return Product{"space", 0};
        if (std::holds_alternative<parser::Let>(node))        return Product{"region", 0};
        if (auto fn = std::get_if<parser::Fn>(&node)) {
            if (fn->body)
                return Product{"fn", 0};
            for (const auto& parameter : fn->parameters)
                if (parameter.name)
                    return Product{"fnproto", 0};
            return Product{"fntype", 0};
        }
        return {};
    }

    std::optional<Product> definition(const parser::Parsent& source, const parser::Form& form,
                                       const Bindings& captures, Known local,
                                       unsigned depth) const {
        const auto declared = constructor_kind(spelling(source, form.result));
        if (!declared.empty() && declared != "enum")
            return Product{declared, 1};
        auto fallback = declared.empty() ? std::optional<Product>{} : Product{declared, 1};
        if (!depth)
            return fallback;
        for (const auto& parameter : form.parameters) {
            auto kind = constructor_kind(spelling(source, parameter.constraint));
            local.insert_or_assign(parameter.name.text, kind.empty() ?
                std::optional<Product>{} : Product{kind, 0});
        }

        auto body = std::get_if<parser::ParsentRef>(&form.body);
        std::optional<parser::ParsentRef> result;
        if (body) {
            result = *body;
        } else {
            const auto& block = std::get<parser::Scope>(form.body);
            result = block.tail;
            for (const auto& stmt : block.statements) {
                if (auto decl = std::get_if<parser::Declaration>(&stmt); decl && decl->label) {
                    local.insert_or_assign(decl->label->text,
                        expression(source, decl->target, captures, local, depth));
                } else if (auto do_stmt = std::get_if<parser::DoStmt>(&stmt)) {
                    auto exit = std::get_if<parser::Exit>(&source[do_stmt->value].as);
                    if (exit && exit->kind == ExitKind::done) {
                        result = exit->value;
                        break;
                    }
                } else if (std::holds_alternative<parser::Import>(stmt)) {
                    // A bulk import can shadow bindings used in the returned expression.
                    return fallback;
                }
            }
        }
        if (!result)
            return fallback;
        if (auto exit = std::get_if<parser::Exit>(&source[*result].as);
            exit && exit->kind == ExitKind::done)
            result = exit->value;
        if (result) {
            if (auto product = expression(source, *result, captures, local, depth,
                                          !form.result || spelling(source, form.result) == "type")) {
                ++product->order;
                if (declared.empty() || (product->kind == declared && product->order == 1))
                    return product;
            }
        }
        return fallback;
    }

public:
    explicit Products(const Compctx* ctx) : ctx(ctx) {}

    std::optional<Product> resolve(const parser::Parsent& source, const parser::Form& form) const {
        return definition(source, form, {}, {}, 32);
    }

    std::optional<Product> resolve(const Form& form, unsigned depth) const {
        std::string_view declared;
        if (form.result)
            if (auto category = constraint_kind(*form.result, *ctx))
                declared = constructor_kind(kind_spelling(*category));
        if (!declared.empty() && declared != "enum")
            return Product{declared, 1};
        auto body = std::get_if<FormBody>(&form.body);
        if (body) {
            const auto& syntax = std::get<parser::Form>((*body->source)[body->definition].as);
            auto product = definition(*body->source, syntax, body->captures, {}, depth);
            if (declared.empty() || (product && product->kind == declared && product->order == 1))
                return product;
        }
        return declared.empty() ? std::optional<Product>{} : Product{declared, 1};
    }
};
}

std::optional<Product> form_product(const Form& form, const Compctx& ctx) {
    return Products(&ctx).resolve(form, 32);
}

std::optional<Product> form_product(const parser::Parsent& source, const parser::Form& form) {
    return Products(nullptr).resolve(source, form);
}

void write_product(std::ostream& out, const Product& product) {
    out << "{\"kind\":";
    write_string(out, product.kind);
    out << ",\"order\":" << product.order;
    if (!product.variants.empty()) {
        out << ",\"variants\":";
        write_array(out, product.variants, [&](auto name) { write_string(out, name); });
    }
    out << '}';
}
}
