#include "product.hpp"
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
            if (std::holds_alternative<Struct>(compent)) return Product{"struct", 0};
            if (std::holds_alternative<Enum>(compent))   return Product{"enum", 0};
            if (std::holds_alternative<Union>(compent))  return Product{"union", 0};
            if (std::holds_alternative<Tuple>(compent))  return Product{"tuple", 0};
            if (std::holds_alternative<Array>(compent))  return Product{"array", 0};
            if (std::holds_alternative<Type>(compent))   return Product{"type", 0};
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
        if (std::holds_alternative<parser::PatternExpression>(node)) return Product{"pattern", 0};
        if (std::holds_alternative<parser::Struct>(node))     return Product{"struct", 0};
        if (std::holds_alternative<parser::Enum>(node))       return Product{"enum", 0};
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
        if (auto kind = constructor_kind(spelling(source, form.result)); !kind.empty())
            return Product{kind, 1};
        if (!depth)
            return {};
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
                    return {};
                }
            }
        }
        if (!result)
            return {};
        if (auto exit = std::get_if<parser::Exit>(&source[*result].as);
            exit && exit->kind == ExitKind::done)
            result = exit->value;
        if (result) {
            if (auto product = expression(source, *result, captures, local, depth,
                                          !form.result || spelling(source, form.result) == "type")) {
                ++product->order;
                return product;
            }
        }
        return {};
    }

public:
    explicit Products(const Compctx* ctx) : ctx(ctx) {}

    std::optional<Product> resolve(const parser::Parsent& source, const parser::Form& form) const {
        return definition(source, form, {}, {}, 32);
    }

    std::optional<Product> resolve(const Form& form, unsigned depth) const {
        if (form.result)
            if (auto category = constraint_kind(*form.result, *ctx))
                if (auto kind = constructor_kind(kind_spelling(*category)); !kind.empty())
                    return Product{kind, 1};
        auto body = std::get_if<FormBody>(&form.body);
        if (!body)
            return {};
        const auto& syntax = std::get<parser::Form>((*body->source)[body->definition].as);
        return definition(*body->source, syntax, body->captures, {}, depth);
    }
};
}

std::optional<Product> form_product(const Form& form, const Compctx& ctx) {
    return Products(&ctx).resolve(form, 32);
}

std::optional<Product> form_product(const parser::Parsent& source, const parser::Form& form) {
    return Products(nullptr).resolve(source, form);
}
}
