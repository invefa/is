#include "state.hpp"

namespace islang::parser {
Result<ParsentRef> Parser::parse_concept(std::size_t begin, Span keyword) {
    if (!take("{"))
        return expected("expected '{' after concept");
    Concept form;
    std::vector<Span> operators{keyword};
    while (token.text != "}") {
        // A top-level arrow belongs to the requirement. Subexpressions
        // inside delimiters retain their ordinary expression grammar.
        auto saved = std::exchange(requirement_boundary, boundary());
        auto subject = expression();
        requirement_boundary = saved;
        if (!subject)
            return subject.error();
        const bool exact = take("<=>");
        if (!exact && !take("=>"))
            return expected("expected '=>' or '<=>' in a concept requirement");
        auto relation = previous();
        operators.push_back(relation);
        auto category = category_constraint();
        auto constraint = category ? Result<ParsentRef>{*category} : expression();
        if (!constraint)
            return constraint.error();
        form.requirements.push_back({*subject, *constraint, relation, exact});
        if (!take(",") && !take(";"))
            break;
    }
    if (!take("}"))
        return expected("expected '}' after concept");
    return node(begin, std::move(form), std::move(operators));
}
} // namespace islang::parser
