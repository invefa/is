#include "parser.hpp"
#include "compiler/lexer/lexer.hpp"

namespace islang {
namespace {
using namespace parser;

class Parser {
    const std::vector<Token>& tokens;
    std::size_t               index{};
    Token                     token;
    std::size_t               end{};
    Parsent                   parsent;

    void advance() {
        end   = token.span.end;
        token = tokens[++index];
    }

    bool take(std::string_view text) {
        if (token.text != text)
            return false;
        advance();
        return true;
    }

    Diag expected(std::string text) const {
        return {DiagId::expected_token, token.span, std::move(text)};
    }

    Result<Name> name() {
        if (token.kind != TokenKind::word || token.text == "let" || token.text == "mut" ||
            token.text == "enum" || token.text == "union" || token.text == "use" ||
            token.text == "struct" || token.text == "const" || token.text == "space" ||
            token.text == "pub" || token.text == "type" || token.text == "fn" ||
            token.text == "if" || token.text == "else" || token.text == "true" ||
            token.text == "false")
            return Diag{DiagId::expected_name, token.span, "expected identifier"};
        Name result{std::string(token.text), token.span};
        advance();
        return result;
    }

    ParsentRef node(std::size_t begin, AstNodeAs form) {
        ParsentRef ref{parsent.nodes.size()};
        parsent.nodes.push_back({{begin, end}, std::move(form)});
        return ref;
    }

    Result<ParsentRef> members(ParsentRef base) {
        Member form{base, {}};
        do {
            if (token.kind == TokenKind::digits) {
                form.selectors.emplace_back(Index{std::string(token.text), token.span});
                advance();
            } else {
                auto label = name();
                if (!label)
                    return label.error();
                form.selectors.emplace_back(std::move(label).value());
            }
        } while (take("::"));
        return node(parsent[base].span.begin, std::move(form));
    }

    Result<ParsentRef> path() {
        auto begin = token.span.begin;
        auto label = name();
        if (!label)
            return label.error();
        auto ref = node(begin, std::move(label).value());

        // The atomic operand of @ and @: includes its qualified name.
        if (take("::"))
            return members(ref);
        return ref;
    }

    Result<ParsentRef> primary() {
        auto begin = token.span.begin;
        if (take("!")) {
            // Postfix calls, indexing and solving bind before the prefix operation.
            auto operand = postfix();
            if (!operand)
                return operand.error();
            return node(begin, LogicalNot{*operand});
        }
        if (take("true"))
            return node(begin, Literal{true});
        if (take("false"))
            return node(begin, Literal{false});
        if (take("if")) {
            if (!take("("))
                return expected("expected '(' after if");
            auto condition = expression();
            if (!condition)
                return condition.error();
            if (!take(")"))
                return expected("expected ')' after condition");
            auto consequent = expression();
            if (!consequent)
                return consequent.error();
            Conditional branch{*condition, *consequent, {}};
            if (take("else")) {
                auto alternative = expression();
                if (!alternative)
                    return alternative.error();
                branch.alternative = *alternative;
            }
            return node(begin, branch);
        }
        if (take("enum"))
            return parse_enum(begin);
        if (take("fn"))
            return parse_fn(begin);
        if (take("type")) {
            auto underlying = postfix();
            if (!underlying)
                return underlying.error();
            return node(begin, Type{*underlying});
        }
        if (take("@")) {
            bool resolve = take(":");
            auto target  = primary();
            if (!target)
                return target.error();
            return node(begin, Retain{*target, resolve});
        }
        if (take("let"))
            return region_form(begin);
        if (take("(")) {
            Group group;
            if (!take(")")) {
                auto inner = expression();
                if (!inner)
                    return inner.error();
                if (take(",")) {
                    Tuple tuple{{*inner}};
                    while (token.text != ")") {
                        auto part = expression();
                        if (!part)
                            return part.error();
                        tuple.parts.push_back(*part);
                        if (!take(","))
                            break;
                    }
                    if (!take(")"))
                        return expected("expected ')'");
                    return node(begin, std::move(tuple));
                }
                group.inner = *inner;
                if (!take(")"))
                    return expected("expected ')'");
            }
            return node(begin, group);
        }
        bool constant = take("const");
        if (constant && token.text != "{") {
            auto operand = primary();
            if (!operand)
                return operand.error();
            return node(begin, ConstExpr{*operand});
        }
        bool space      = !constant && take("space");
        bool structure  = !constant && !space && take("struct");
        bool union_type = !constant && !space && !structure && take("union");
        if (space || structure || union_type || token.text == "{") {
            if (!take("{"))
                return expected("expected '{'");
            auto body = block(true, structure || union_type);
            if (!body)
                return body.error();
            if (!take("}"))
                return expected("expected '}'");
            if (space)
                return node(begin, Space{std::move(body).value()});
            if (constant)
                return node(begin, ConstScope{std::move(body).value()});
            if (structure)
                return node(begin, Struct{std::move(body).value()});
            if (union_type)
                return node(begin, Union{std::move(body).value()});
            return node(begin, std::move(body).value());
        }
        bool negative = take("-");
        if (negative || token.kind == TokenKind::digits) {
            if (token.kind != TokenKind::digits)
                return expected("expected integer digits");
            std::string spelling  = negative ? "-" : "";
            spelling             += token.text;
            advance();
            return node(begin, Literal{std::move(spelling)});
        }
        return path();
    }

    Result<ParsentRef> parse_enum(std::size_t begin) {
        if (!take("{"))
            return expected("expected '{' after enum");
        Enum form;
        while (token.text != "}") {
            auto label = name();
            if (!label)
                return label.error();
            std::optional<ParsentRef> payload;
            if (token.text == "(") {
                // Reuse the type forms for a single payload, tuple payload, and unit.
                auto type = primary();
                if (!type)
                    return type.error();
                payload = *type;
            }
            form.variants.push_back({std::move(label).value(), payload});
            if (!take(","))
                break;
        }
        if (!take("}"))
            return expected("expected '}' after enum variants");
        return node(begin, std::move(form));
    }

    Result<ParsentRef> parse_fn(std::size_t begin) {
        if (!take("("))
            return expected("expected parameter list");
        std::vector<Parameter> parameters;
        if (token.text != ")") {
            do {
                std::optional<Name> label;
                if (token.kind == TokenKind::word && tokens[index + 1].text == ":") {
                    auto identifier = name();
                    if (!identifier)
                        return identifier.error();
                    label = std::move(identifier).value();
                    advance();
                }
                auto type = expression();
                if (!type)
                    return type.error();
                parameters.push_back({std::move(label), *type});
            } while (take(","));
        }
        if (!take(")") || !take(":"))
            return expected("expected fn result type");
        auto result = postfix();
        if (!result)
            return result.error();
        Fn form{std::move(parameters), *result, {}};
        if (token.text == "{") {
            auto body = primary();
            if (!body)
                return body.error();
            form.body = *body;
        } else if (take("=>")) {
            auto body = expression();
            if (!body)
                return body.error();
            form.body = *body;
        }
        return node(begin, std::move(form));
    }

    static int precedence(std::string_view op) {
        if (op == "==" || op == "!=")
            return 1;
        if (op == "<" || op == ">" || op == "<=" || op == ">=")
            return 2;
        if (op == "+" || op == "-")
            return 3;
        if (op == "*" || op == "/" || op == "%")
            return 4;
        return 0;
    }

    Result<ParsentRef> postfix() {
        auto begin = token.span.begin;
        auto lhs   = primary();
        if (!lhs)
            return lhs.error();
        for (;;) {
            if (take("::")) {
                auto selected = members(*lhs);
                if (!selected)
                    return selected.error();
                lhs = *selected;
            } else if (take("!"))
                lhs = node(begin, Solve{*lhs});
            else if (take("(")) {
                FnCall call{*lhs, {}};
                if (token.text != ")") {
                    do {
                        auto arg = expression();
                        if (!arg)
                            return arg.error();
                        call.arguments.push_back(*arg);
                    } while (take(","));
                }
                if (!take(")"))
                    return expected("expected ')'");
                lhs = node(begin, std::move(call));
            } else if (take("[")) {
                do {
                    Subscript suffix{*lhs, {}};
                    do {
                        auto index = expression();
                        if (!index)
                            return index.error();
                        suffix.indices.push_back(*index);
                    } while (take(","));
                    lhs = node(begin, std::move(suffix));
                } while (take(";"));
                if (!take("]"))
                    return expected("expected ']'");
                parsent.nodes[static_cast<std::size_t>(*lhs)].span.end = end;
            } else
                break;
        }
        return lhs;
    }

    Result<ParsentRef> expression(int minimum = 1) {
        auto begin = token.span.begin;
        auto lhs   = postfix();
        if (!lhs)
            return lhs.error();
        while (precedence(token.text) >= minimum) {
            auto op = token;
            advance();
            auto rhs = expression(precedence(op.text) + 1);
            if (!rhs)
                return rhs.error();
            lhs = node(begin, Binary{std::string(op.text), op.span, *lhs, *rhs});
        }
        return lhs;
    }

    Result<ParsentRef> region_form(std::size_t begin) {
        bool mut = take("mut");
        if (token.text != ":")
            return expected("expected ':'");
        return region_after_name(begin, mut);
    }

    Result<ParsentRef> region_after_name(std::size_t begin, bool mut) {
        if (token.text != "=" && !take(":"))
            return expected("expected ':'");
        Let let{mut, {}, {}};
        if (token.text != "=") {
            auto type = postfix();
            if (!type)
                return type.error();
            let.type = *type;
        }
        if (take("=")) {
            auto initial = expression();
            if (!initial)
                return initial.error();
            let.initial = *initial;
        }
        return node(begin, let);
    }

    Status declaration_list(Scope& body, bool regions, bool implicit_fields,
                            bool exported = false) {
        bool grouped = !implicit_fields && take("{");
        do {
            auto begin = token.span.begin;
            bool mut   = regions && take("mut");
            auto label = name();
            if (!label)
                return label.error();
            if (!regions && !take("="))
                return expected("expected '='");
            auto value = regions ? region_after_name(begin, mut) : expression();
            if (!value)
                return value.error();
            body.statements.emplace_back(Declaration{std::move(label).value(), *value, exported});
            if (!take(","))
                break;
            if ((grouped || implicit_fields) && token.text == "}")
                break;
        } while (true);
        if (grouped) {
            if (!take("}"))
                return expected("expected '}'");
            take(";");
        } else if (!(implicit_fields && token.text == "}") && !take(";"))
            return expected("expected ';'");
        return std::monostate{};
    }

    Result<Scope> block(bool braced, bool members = false) {
        Scope body;
        while (token.kind != TokenKind::end && !(braced && token.text == "}")) {
            bool exported = take("pub");
            if (exported && token.text != "use")
                return expected("expected use after pub");
            if (take("use")) {
                if (token.text != "{" &&
                    !(token.kind == TokenKind::word && tokens[index + 1].text == "="))
                {
                    if (exported)
                        return expected("expected named export");
                    auto space = expression();
                    if (!space)
                        return space.error();
                    body.statements.emplace_back(Import{*space});
                    if (!take(";"))
                        return expected("expected ';'");
                    continue;
                }
                if (auto status = declaration_list(body, false, false, exported); !status)
                    return status.error();
                continue;
            }
            if (token.text == "let") {
                auto next = tokens[index + 1];
                if (next.text == "mut")
                    next = tokens[index + 2];
                if (next.kind == TokenKind::word || next.text == "{") {
                    advance();
                    if (auto status = declaration_list(body, true, false); !status)
                        return status.error();
                    continue;
                }
            }
            if (members && token.kind == TokenKind::word &&
                (tokens[index + 1].text == ":" || tokens[index + 1].text == "=") &&
                token.text != "let")
            {
                if (auto status = declaration_list(body, true, true); !status)
                    return status.error();
                continue;
            }
            {
                auto lhs = expression();
                if (!lhs)
                    return lhs.error();
                if (take("=")) {
                    auto rhs = expression();
                    if (!rhs)
                        return rhs.error();
                    body.statements.emplace_back(Assignment{*lhs, *rhs});
                } else if (token.text == ";") {
                    if (std::holds_alternative<Let>(parsent[*lhs].as))
                        body.statements.emplace_back(Declaration{std::nullopt, *lhs});
                    else
                        body.statements.emplace_back(DoStmt{*lhs});
                } else {
                    if (token.kind != TokenKind::end && !(braced && token.text == "}"))
                        return expected("unexpected token after result");
                    body.tail = *lhs;
                    break;
                }
            }
            if (!take(";"))
                return expected("expected ';'");
        }
        return body;
    }

public:
    explicit Parser(const std::vector<Token>& input) : tokens(input), token(input.front()) {}

    Result<Parsent> run() {
        auto root = block(false);
        if (!root)
            return root.error();
        parsent.root = std::move(root).value();
        return std::move(parsent);
    }
};
} // namespace

Result<parser::Parsent> parse(std::string_view source) {
    auto tokens = lex(source);
    if (!tokens)
        return tokens.error();
    return Parser(*tokens).run();
}
} // namespace islang
