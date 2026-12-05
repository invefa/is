"use strict";

const declarations = new Set(["binding", "export", "module"]);
const scopes = new Set(["file", "scope", "scoped binding", "constscope", "space", "struct", "union", "form body"]);
const typeKinds = new Set(["type", "basetype", "tuple", "array", "slice", "pointer", "sum", "sumtype", "fnproto", "fntype"]);
const patternRoles = {
    "pattern field": "Field selector",
    "pattern member": "Member binding",
    "pattern capture": "Capture",
    "pattern tuple selector": "Tuple selector",
    "pattern index capture": "Index capture",
    "pattern parameter": "Parameter selector",
};

const knownKinds = new Set([
    ...typeKinds, "struct", "enum", "union", "literal", "expr", "region", "name",
    "scope", "constscope", "space", "fn", "form", "concept", "pattern",
]);

function hasDeclarationTarget(node) {
    // Pattern captures and selection aliases also use "binding" nodes, with no initializer.
    return declarations.has(node.kind) && node.children.length > 0;
}

// A form can have a known lexical binding before its body has ever been
// instantiated. Track those names without trying to elaborate dependent code.
function declaredKinds(syntax, resolved, entities = []) {
    const hints = new Map();
    if (!syntax) {
        return hints;
    }
    const { nodes } = syntax;
    const key = span => span.join(":");
    const lookup = (env, name) => {
        for (let scope = env; scope; scope = scope.parent) {
            if (scope.bindings.has(name)) {
                return scope.bindings.get(name);
            }
        }
        return undefined;
    };
    const nested = parent => ({ bindings: new Map(), parent });

    function resolvePath(children, env, onMember) {
        let target = entity(children[0], env);
        for (const member of children.slice(1)) {
            const known = resolved.get(key(member.selection));
            if (known) {
                target = known;
            } else if (target?.captures) {
                target = target.captures.get(member.label);
            } else if (target?.kind === "enum" && target.variants?.includes(member.label)) {
                target = { kind: "enum variant" };
            } else if (target?.kind === "space" || target?.kind === "enum") {
                const link = target.links?.find(item => item.name === member.label);
                target = entities[link?.target];
            } else {
                target = undefined;
            }
            onMember?.(member, target);
        }
        return target;
    }

    function entity(node, env) {
        if (!node) {
            return undefined;
        }
        const known = resolved.get(key(node.selection ?? node.range));
        if (known) {
            return known;
        }
        switch (node.kind) {
            case "name": return lookup(env, node.label);
            case "path": return resolvePath(node.children.map(id => nodes[id]), env);
            case "form application": {
                const product = entity(nodes[node.children[0]], env)?.product;
                if (!product) return undefined;
                if (product.order === 1) return { kind: product.kind, variants: product.variants };
                return { kind: "form", product: { ...product, order: product.order - 1 } };
            }
            case "enum": return { kind: "enum", variants: node.children.map(id => nodes[id])
                .filter(child => child.kind === "variant").map(child => child.label) };
            case "const": return { kind: "constexpr" };
            case "never type": return { kind: "basetype" };
            case "string": return { kind: "literal" };
            case "mod": return { kind: "space" };
            case "fn signature": return { kind: "fntype" };
            case "group": return entity(nodes[node.children[0]], env);
            default: return knownKinds.has(node.kind) ?
                { kind: node.kind, product: node.product } : undefined;
        }
    }

    function binding(node, env, fields) {
        let target = entity(node, env) ?? entity(nodes[node.children[0]], env);
        if (fields && target?.kind === "region") {
            target = { ...target, kind: "field position" };
        }
        return target;
    }

    function hint(span, value, role) {
        if (value) {
            hints.set(key(span), { range: span, entity: value, role });
        }
    }

    function pathMember(node) {
        const parts = node.children.map(id => nodes[id]);
        const owner = parts.shift();
        if (owner?.kind !== "name" || owner.builtin || !parts.length) return undefined;
        return { owner, path: parts.map(part => part.label), leaf: parts.at(-1) };
    }

    function lexicalCaptures(node, env) {
        while (node?.kind === "group") node = nodes[node.children[0]];
        if (node?.kind === "name" && !node.builtin)
            return lookup(env, node.label)?.lexicalPattern;
        if (node?.label !== "Lexical pattern") return undefined;

        const captures = new Map();
        const pending = [...node.children];
        while (pending.length) {
            const child = nodes[pending.pop()];
            if (child.kind === "pattern capture" || child.kind === "pattern index capture") {
                captures.set(child.label, {
                    kind: "lexical capture", declaration: child.selection,
                    definition: child.range,
                });
            }
            for (const id of child.children) pending.push(id);
        }
        return captures;
    }

    function parameterKind(node, env) {
        while (node.kind === "group" ||
            (node.kind === "pattern" && (!node.label || node.label === "Keyword category") &&
                node.children.length === 1)) {
            node = nodes[node.children[0]];
        }
        if (node.kind === "kind") return node.label;
        const constraint = entity(node, env);
        if (constraint?.kind === "kind") return constraint.detail;
        return undefined;
    }

    function visit(node, env, deferred, fields = false) {
        const children = node.children.map(id => nodes[id]);
        if (hasDeclarationTarget(node)) {
            const entity = binding(node, env, fields);
            const target = { kind: "binding", ...entity, declaration: node.selection,
                definition: node.range };
            target.lexicalPattern = lexicalCaptures(children[0], env);
            for (const child of children) visit(child, env, deferred);
            env.bindings.set(node.label, target);
            if (deferred) {
                hint(node.selection, target, "binding");
            }
            return;
        }
        if (node.kind === "name" && !node.selection && deferred) {
            hint(node.range, lookup(env, node.label), "reference");
            return;
        }
        if (node.kind === "form" || node.kind === "fn" || node.kind === "fn signature") {
            const local = nested(env);
            const form = node.kind === "form";
            for (const child of children) {
                if (child.kind !== "parameter") {
                    visit(child, local, form || deferred);
                    continue;
                }
                const declaration = nodes[child.children[0]];
                const captures = form ? lexicalCaptures(declaration, local) : undefined;
                const kind = captures ? "space" : form ? parameterKind(declaration, local) : "region";
                const target = {
                    kind, declaration: child.selection, definition: child.range,
                    parameter: "parameter", formParameter: form, captures,
                };
                visit(declaration, form ? local : env, form || deferred);
                target.guarantees = form ? entity(declaration, local)?.guarantees : undefined;
                local.bindings.set(child.label, target);
                hint(child.selection, target, "parameter");
            }
            return;
        }
        if (node.kind === "kind") {
            hint(node.selection, { kind: "kind", category: node.label }, "reference");
            for (const child of children) visit(child, env, deferred);
            return;
        }
        if (node.kind === "prelude") {
            hint(node.selection, { kind: "space" }, "reference");
            return;
        }
        if (Object.hasOwn(patternRoles, node.kind)) {
            const capture = node.kind === "pattern capture" || node.kind === "pattern index capture";
            hint(node.selection, {
                kind: capture ? "variable" : "field position",
                parameter: node.kind === "pattern parameter" ? "parameter" : undefined,
                patternRole: patternRoles[node.kind],
                subpattern: children[0].range,
                constraint: children[1]?.range,
            }, capture ? "binding" : "reference");
            for (const child of children) visit(child, env, deferred);
            return;
        }
        if (node.kind === "concept requirement") {
            const subject = children[0];
            const member = subject.kind === "path" ? pathMember(subject) : undefined;
            const bound = member && lookup(env, member.owner.label);
            if (bound?.parameter && node.label === "=>" && children[1].kind === "fn signature") {
                hint(member.leaf.selection, {
                    kind: "fn", requirement: true, signatureRange: children[1].range,
                }, "reference");
            }
        }
        if (node.kind === "path") {
            const member = pathMember(node);
            const guarantees = member && lookup(env, member.owner.label)?.guarantees;
            if (guarantees) {
                const matches = guarantees.filter(item => item.path.length === member.path.length &&
                    item.path.every((part, i) => part === member.path[i]));
                const guarantee = matches.find(item => item.kind === "fn") ?? matches[0];
                if (guarantee) hint(member.leaf.selection, {
                    kind: guarantee.kind, guarantee, path: [member.owner.label, ...member.path].join("::"),
                }, "reference");
            }
            if (deferred) {
                resolvePath(children, env, (part, target) => hint(part.selection, target, "reference"));
            }
            visit(children[0], env, deferred);
            return;
        }
        if (deferred && (node.kind === "variant" || node.kind === "component")) {
            const kind = node.kind === "variant" ? "enum variant" : "literal";
            hint(node.selection, { kind }, "member");
        }
        if (node.kind === "dot") {
            // An unqualified RHS first searches the left operand's members.
            visit(children[0], env, deferred);
            if (children[1].kind !== "name") {
                visit(children[1], env, deferred);
            }
            return;
        }
        const local = scopes.has(node.kind) ? nested(env) : env;
        if (node.kind === "space") {
            for (const child of children.filter(hasDeclarationTarget)) {
                local.bindings.set(child.label, binding(child, local, false));
            }
        }
        for (const child of children) {
            visit(child, local, deferred || node.kind === "concept", node.kind === "struct" || node.kind === "union");
        }
    }

    visit(nodes[syntax.root], nested(), false);
    return hints;
}

module.exports = { declaredKinds };
