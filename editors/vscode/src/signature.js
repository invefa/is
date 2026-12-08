"use strict";

function signatureParts(text, opening) {
    const closing = opening === "(" ? ")" : ">";
    const start = text.indexOf(opening);
    if (start < 0) return undefined;
    const delimiters = [];
    const parameters = [];
    let part = start + 1;
    let separator = "";
    let quoted = "";
    for (let i = part; i < text.length; i++) {
        const character = text[i];
        if (quoted) {
            if (character === "\\") i++;
            else if (character === quoted) quoted = "";
            continue;
        }
        if (character === '"' || character === "'") {
            quoted = character;
            continue;
        }
        if (character === "$" && text[i + 1] && "$(){}[]<>,;".includes(text[i + 1])) {
            i++;
            continue;
        }
        if (!delimiters.length && (character === closing || character === "," || character === ";")) {
            const spelling = text.slice(part, i).trim();
            if (spelling) parameters.push({ spelling, separator });
            if (character === closing) {
                const rest = text.slice(i + 1).trim();
                return { parameters, result: rest.startsWith(":") ? rest.slice(1).trim() : "" };
            }
            separator = character;
            part = i + 1;
        } else if ("(<[{".includes(character)) {
            delimiters.push(")>]}"["(<[{".indexOf(character)]);
        } else if (delimiters.at(-1) === character) {
            delimiters.pop();
        }
    }
    return undefined;
}

function formatTerm(text) {
    return text.trim().replace(/"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|\$[:;,]|(?<!:):(?!:)\s*|[,;]\s*/g,
        part => /^[:;,]/.test(part) ? part[0] + " " : part);
}

function signatureInfo(entity, definition) {
    if (!["fn", "fnproto", "fntype", "form"].includes(entity?.kind)) return undefined;
    const form = entity.kind === "form";
    const keyword = form ? (entity.nonHygienic ? "form!" : "form") : "fn";
    const open = form ? "<" : "(";
    const close = form ? ">" : ")";
    const semantic = signatureParts(entity.detail ?? entity.valueType ?? "", open);
    const preview = (definition?.preview ?? entity.definition?.preview ?? "").replace(/\s*(?:\{ … \}|=> …)$/, "");
    const formStart = preview.search(form ? /\bform\b/ : /\bfn\b/);
    const declared = formStart < 0 ? undefined : signatureParts(preview.slice(formStart), open);
    if (!semantic && !declared) return undefined;
    const source = declared?.parameters.length === semantic?.parameters.length ? declared : semantic ?? declared;
    const parameters = source.parameters.map((parameter, index) => {
        const actual = semantic?.parameters[index]?.spelling;
        const specific = /^(\p{XID_Continue}+)[!?]?\s*:(?!=|:)/u.exec(parameter.spelling);
        const hasName = actual && /^(\p{XID_Continue}+)[!?]?\s*:(?!=|:)/u.test(actual);
        return {
            separator: parameter.separator || (index ? "," : ""),
            name: specific?.[1],
            text: formatTerm(actual && specific && !hasName
                ? specific[0] + " " + actual : actual || parameter.spelling),
        };
    });
    // The completed signature supplies the return type or kind when syntax omits it.
    const result = semantic?.result || declared?.result || "";
    return { keyword, open, close, parameters, result: result ? formatTerm(result) : "" };
}

function signatureText(info, spelling = "", withKeyword = true) {
    const parameters = info.parameters.map(p => (p.separator ? p.separator + " " : "") + p.text);
    const lead = (withKeyword ? info.keyword : "") + (spelling ? (withKeyword ? " " : "") + spelling : "");
    return lead + info.open + parameters.join("") + info.close + (info.result ? ": " + info.result : "");
}

function declaredFormGroup(entity, group) {
    if (entity?.kind !== "form" || group === 0) return undefined;
    const preview = (entity.definition?.preview ?? "").replace(/\s*(?:\{ … \}|=> …)$/, "");
    const start = preview.search(/\bform\b/);
    const declared = start < 0 ? undefined : signatureParts(preview.slice(start), "<");
    if (!declared) return undefined;
    const groups = [[]];
    for (const parameter of declared.parameters) {
        if (parameter.separator === ";") groups.push([]);
        const current = groups.at(-1);
        current.push({ separator: current.length ? "," : "", text: formatTerm(parameter.spelling) });
    }
    if (!groups[group]) return undefined;
    const result = group + 1 < groups.length ? "form" : declared.result;
    return { keyword: entity.nonHygienic ? "form!" : "form", open: "<", close: ">", parameters: groups[group],
        result: formatTerm(result) };
}

module.exports = { declaredFormGroup, signatureInfo, signatureText };

