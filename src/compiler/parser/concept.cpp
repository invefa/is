#include "state.hpp"

namespace islang::parser {
Result<ParsentRef> Parser::parse_concept(std::size_t begin, Span keyword) {
    const bool closed = take("{");
    Concept form;
    std::vector<Span> operators{keyword};
    struct Restore {
        Parser& parser;
        bool* subject;
        std::optional<Boundary> links;
        ~Restore() {
            parser.concept_subject = subject;
            parser.concept_link_boundary = links;
        }
    } restore{*this, concept_subject, concept_link_boundary};
    concept_link_boundary = closed ? std::nullopt : std::optional{boundary()};
    while (!closed || token.text != "}") {
        const auto start = token.span.begin;
        Scope setup;
        bool uses_subject = false;
        concept_subject = &uses_subject;
        if (closed && starts_binding()) {
            auto parsed = statement(setup, true, false);
            if (!parsed)
                return parsed.error();
            if (setup.tail)
                return expected("expected a concept setup statement");
            auto scope = node(start, std::move(setup));
            form.setup.push_back({form.requirements.size(), scope, uses_subject});
            form.subject |= uses_subject;
            continue;
        }
        auto saved = std::exchange(requirement_boundary, boundary());
        auto subject = expression();
        requirement_boundary = saved;
        if (!subject)
            return subject.error();
        const bool exact = take("<=>");
        if (!exact && !take("=>")) {
            if (!closed || !take(";"))
                return expected("expected '=>' or '<=>' in a concept requirement");
            setup.statements.emplace_back(DoStmt{*subject});
            auto scope = node(start, std::move(setup));
            form.setup.push_back({form.requirements.size(), scope, uses_subject});
            form.subject |= uses_subject;
            continue;
        }
        auto relation = previous();
        operators.push_back(relation);
        auto category = category_constraint();
        auto constraint = category ? Result<ParsentRef>{*category} : expression();
        if (!constraint)
            return constraint.error();
        form.requirements.push_back({*subject, *constraint, relation, exact});
        form.subject |= uses_subject;
        if (closed ? (!take(",") && !take(";")) : !take("&"))
            break;
    }
    if (closed && !take("}"))
        return expected("expected '}' after concept");
    return node(begin, std::move(form), std::move(operators));
}
} // namespace islang::parser
