"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs/promises");
const os = require("node:os");
const path = require("node:path");
const vscode = require("vscode");
const { legend } = require("../src/providers");
const { Analysis } = require("../src/analysis");

async function waitFor(operation, timeout = 8000) {
    const deadline = Date.now() + timeout;
    do {
        const result = await operation();
        if (result) {
            return result;
        }
        await new Promise(resolve => setTimeout(resolve, 40));
    } while (Date.now() < deadline);
    throw new Error("Timed out waiting for the VS Code feature.");
}

async function checkModules() {
    const dir = await fs.mkdtemp(path.join(os.tmpdir(), "islang-vscode-mod-"));
    const library = path.join(dir, "math.is");
    const entry = path.join(dir, "main.iss");
    try {
        await fs.writeFile(library, "pub fn step(n:i32):i32 { n + 1 }");
        await fs.writeFile(entry, "use mod math;\nmath::step(41)");
        const document = await vscode.workspace.openTextDocument(vscode.Uri.file(entry));
        await vscode.window.showTextDocument(document);
        const hovers = await vscode.commands.executeCommand(
            "vscode.executeHoverProvider", document.uri, new vscode.Position(1, 7),
        );
        const signatures = hovers.flatMap(hover => hover.contents)
            .map(item => (typeof item === "string" ? item : item.value).replaceAll("\\", ""));
        assert.ok(signatures.some(text => text.includes("fn math::step(n: i32): i32")),
            JSON.stringify(signatures));
        assert.ok(signatures.every(text => !text.includes("n + 1")));

        const libDoc = await vscode.workspace.openTextDocument(vscode.Uri.file(library));
        const editor = await vscode.window.showTextDocument(libDoc);
        const original = "pub fn step(n:i32):i32 { n + 1 }";
        assert.ok(await editor.edit(edit => edit.replace(
            new vscode.Range(0, 0, 0, libDoc.getText().length), original.replace("step", "next"),
        )));
        await waitFor(() => vscode.languages.getDiagnostics(document.uri).some(
            item => item.message.includes("unknown member 'step'")));
        assert.equal(await fs.readFile(library, "utf8"), original);
        assert.ok(libDoc.isDirty);
        assert.ok(await editor.edit(edit => edit.replace(
            new vscode.Range(0, 0, 0, libDoc.getText().length), original,
        )));
        await waitFor(() => !vscode.languages.getDiagnostics(document.uri).length);

        assert.ok(await editor.edit(edit => edit.replace(
            new vscode.Range(0, 0, 0, libDoc.getText().length), "assert(false);",
        )));
        assert.ok(await libDoc.save());
        await waitFor(() => vscode.languages.getDiagnostics(libDoc.uri).some(
            item => item.message.includes("expected a declaration or import in a module")));
        assert.ok(!vscode.languages.getDiagnostics(document.uri).some(item => item.code === "module"));

        assert.ok(await editor.edit(edit => edit.replace(
            new vscode.Range(0, 0, 0, libDoc.getText().length), "pub fn step(n:i32):i32 { n + 1 }",
        )));
        assert.ok(await libDoc.save());
        await waitFor(() => !vscode.languages.getDiagnostics(libDoc.uri).length &&
            !vscode.languages.getDiagnostics(document.uri).length);
    } finally {
        await fs.rm(dir, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
    }
}

async function tokensByName(document) {
    const tokens = await waitFor(async () => {
        const result = await vscode.commands.executeCommand(
            "vscode.provideDocumentSemanticTokens", document.uri,
        );
        return result?.data.length ? result : undefined;
    });
    const result = [];
    let line = 0;
    let column = 0;
    for (let i = 0; i < tokens.data.length; i += 5) {
        const [lines, columns, length, type] = tokens.data.slice(i, i + 4);
        line += lines;
        column = lines ? columns : column + columns;
        const name = document.getText(new vscode.Range(line, column, line, column + length));
        result.push([name, legend.tokenTypes[type], line]);
    }
    return result;
}

async function checkExamples() {
    const repo = path.resolve(__dirname, "../../..");
    const open = file => vscode.workspace.openTextDocument(vscode.Uri.file(path.join(repo, file)));
    const batch = await open("examples/library/batch_plan.iss");
    const batchTokens = await tokensByName(batch);
    assert.ok(batchTokens.some(([name, type]) => name === "Math" && type === "namespace"));
    assert.ok(batchTokens.some(([name, type]) => name === "gcd" && type === "function"));
    assert.deepEqual(vscode.languages.getDiagnostics(batch.uri), []);

    const packs = await open("examples/comptime/pack.iss");
    const packTokens = await tokensByName(packs);
    assert.ok(packTokens.some(([name, type]) => name === "Parts" && type === "islangConst"));
    assert.deepEqual(vscode.languages.getDiagnostics(packs.uri), []);

    const patterns = await open("examples/composite/patterns.iss");
    const patternTokens = await tokensByName(patterns);
    assert.ok(patternTokens.some(([name, type]) => name === "first_ready" && type === "function"));
    assert.ok(patternTokens.some(([name, type]) => name === "first" && type === "variable"));
    const captureRead = patterns.getText().indexOf("first + second");
    const captureHovers = await vscode.commands.executeCommand(
        "vscode.executeHoverProvider", patterns.uri, patterns.positionAt(captureRead + 1),
    );
    assert.ok(captureHovers.some(hover => hover.contents.some(
        item => (typeof item === "string" ? item : item.value).includes("first: i32"),
    )), JSON.stringify(captureHovers));
    assert.deepEqual(vscode.languages.getDiagnostics(patterns.uri), []);

    const labels = await open("tests/language/control.iss");
    const labelTokens = await tokensByName(labels);
    const labelText = labels.getText();
    for (const [start, count] of [["assert(@(KeepName<@calculated>", 2], ["assert(@(KeepName<KeepName<@nested>", 4]]) {
        const line = labels.positionAt(labelText.indexOf(start)).line;
        const calls = labelTokens.filter(([name, type, row]) => row === line && name === "KeepName" && type === "macro");
        assert.equal(calls.length, count, JSON.stringify(labelTokens.filter(([, , row]) => row === line)));
    }

    const concepts = await open("examples/comptime/concepts.iss");
    const conceptTokens = await tokensByName(concepts);
    assert.ok(conceptTokens.some(([name, type]) => name === "ValidCalculation" && type === "islangConcept"));
    assert.ok(conceptTokens.some(([name, type]) => name === "CanMake" && type === "islangConcept"));
    assert.ok(!conceptTokens.some(([name]) => name === "<=>" || name === "=>"));
    assert.deepEqual(vscode.languages.getDiagnostics(concepts.uri), []);

    const shortCircuit = await vscode.workspace.openTextDocument({
        language: "islang",
        content: "let a = 1;\nuse p = i32 in (concept { a::make => p, a.x => p })!;",
    });
    const shortCircuitTokens = await tokensByName(shortCircuit);
    assert.equal(shortCircuitTokens.filter(([name, type]) => name === "p" && type === "type").length, 3);
    assert.ok(!shortCircuitTokens.some(([name]) => name === "make" || name === "x"));

    const hoverAt = async (document, offset) => {
        const hovers = await vscode.commands.executeCommand("vscode.executeHoverProvider",
            document.uri, document.positionAt(offset));
        return hovers.flatMap(hover => hover.contents).map(item => item.value ?? item)
            .join("\n").replaceAll("&nbsp;", " ");
    };
    const dsl = await open("examples/comptime/lexical_dsl.iss");
    const dslSource = dsl.getText();
    const dslTokens = await tokensByName(dsl);
    const hasDslToken = (name, type) => dslTokens.some(([text, tokenType]) =>
        text === name && tokenType === type);
    const markers = dslTokens.filter(([name, type]) => name === "$" && type === "islangLexicalMarker");
    assert.deepEqual(markers.map(([, , line]) => line),
        [...dslSource.matchAll(/\$/g)].map(marker => dsl.positionAt(marker.index).line));
    assert.equal(dslTokens.filter(([name, type]) => name === "end" && type === "islangLexicalToken").length, 2);
    assert.ok(hasDslToken("}", "islangLexicalToken"));
    assert.ok(hasDslToken("len", "property"));
    for (const spelling of ["P!:", "P::collection", "P::name", "P::body"]) {
        const offset = dslSource.indexOf(spelling);
        assert.ok(offset >= 0, spelling);
        const line = dsl.positionAt(offset).line;
        assert.deepEqual(dslTokens.filter(([name, , row]) => name === "P" && row === line),
            [["P", "namespace", line]], spelling);
    }
    const formHover = await hoverAt(dsl, dslSource.indexOf("\nfor n") + 1);
    assert.match(formHover, /P!:\s*ForSyntax/);
    assert.doesNotMatch(formHover, /type #/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("P!:")), /Lexical pattern parameter/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("P::name")), /Lexical pattern parameter/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("P::collection") + 3), /as collection: Collection/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("items.len")), /items: i32\[2\]/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("items.len") + 6), /Length member/);
    const escape = dslSource.lastIndexOf("$}") + 1;
    assert.match(await hoverAt(dsl, escape), /without using it as a delimiter/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("for<${") + 5), /Lexical argument/);
    assert.match(await hoverAt(dsl, dslSource.indexOf("{\n    total += n")), /Scope/);
    for (const [category, spelling, style] of [
        ["keyword", "on", "islangLexicalKeyword"],
        ["type", "Reading", "type"],
        ["variant", "ready", "enumMember"],
        ["operator", "->", "islangBuiltinOperator"],
        ["function", "notify", "function"],
    ]) {
        assert.ok(hasDslToken(category, style), "Missing color for " + category);
        assert.equal(dslTokens.filter(([name, tokenType]) => name === spelling && tokenType === style).length, 2);
    }
    assert.match(await hoverAt(dsl, dslSource.indexOf("highlight(variant)") + "highlight(".length),
        /Highlight category/);

    const unapplied = await vscode.workspace.openTextDocument({
        language: "islang",
        content: [
            "use Syntax = patt$ _ as input: ::Kinds::Name;",
            "form Apply<P: Syntax> { let (P::input)! = 42; }",
            "form Describe<S: (patt struct), U: patt _> { <S, U> }",
        ].join("\n"),
    });
    const unappliedTokens = await tokensByName(unapplied);
    for (const [name, type, line] of [["P", "namespace", 1], ["S", "struct", 2], ["U", "parameter", 2]]) {
        assert.deepEqual(unappliedTokens.filter(token => token[0] === name),
            [[name, type, line], [name, type, line]]);
    }
    const input = unapplied.getText().lastIndexOf("input");
    assert.match(await hoverAt(unapplied, input), /lexical capture/i);
    const captured = await vscode.commands.executeCommand("vscode.executeDefinitionProvider",
        unapplied.uri, unapplied.positionAt(input));
    assert.ok(captured.some(link =>
        (link.targetSelectionRange ?? link.range).start.character === unapplied.getText().indexOf("input")));

    const missing = shortCircuit.getText().indexOf("make");
    assert.match(await hoverAt(shortCircuit, missing), /Member unavailable/);
    assert.match(await hoverAt(shortCircuit, shortCircuit.getText().indexOf("a.x") + 2), /not checked/);

    const generic = await vscode.workspace.openTextDocument({
        language: "islang",
        content: [
            "concept CanMake<S: patt _> { S::make => fn(i32): i32 }",
            "form Maker<T: CanMake> => T::make;",
        ].join("\n"),
    });
    assert.ok((await tokensByName(generic)).some(([name, type, line]) =>
        name === "make" && type === "function" && line === 1));
    const maker = generic.positionAt(generic.getText().lastIndexOf("make"));
    const makerHover = await hoverAt(generic, generic.offsetAt(maker));
    assert.match(makerHover, /Guaranteed by concept/);
    assert.match(makerHover, /T::make: fn\(i32\): i32/);
    const target = await vscode.commands.executeCommand("vscode.executeDefinitionProvider", generic.uri, maker);
    assert.ok(target.some(link => (link.targetSelectionRange ?? link.range).start.line === 0));

    const expansions = await open("examples/comptime/form_expansion.iss");
    const expansionSource = expansions.getText();
    const formDeclaration = expansionSource.indexOf("form! publish");
    assert.match(await hoverAt(expansions, formDeclaration + "form!".length - 1), /Non-hygienic form/);
    assert.match(await hoverAt(expansions, formDeclaration + "form! ".length), /form! publish/);
    const injectedCall = expansionSource.indexOf("publish!<21>");
    const injectedHover = await hoverAt(expansions, injectedCall);
    assert.match(injectedHover, /Non-hygienic form application/);
    assert.match(injectedHover, /Introduces answer/);
    assert.match(injectedHover, /Transfers control to the caller/);

    const callerValue = expansionSource.lastIndexOf("caller_value!<>");
    for (const offset of [callerValue, callerValue + "caller_value!".length]) {
        const result = await hoverAt(expansions, offset);
        assert.match(result, /Result/);
        assert.match(result, /literal/);
        assert.match(result, /42/);
    }

    const structural = await open("tests/language/patterns.iss");
    const structuralTokens = await tokensByName(structural);
    const patternExample = await open("examples/composite/patterns.iss");
    const exampleTokens = await tokensByName(patternExample);
    for (const text of ["use patt struct", "let patt [", "patt |str, Sample|"]) {
        const offset = patternExample.getText().indexOf(text);
        assert.ok(offset >= 0);
        const line = patternExample.positionAt(offset).line;
        assert.ok(exampleTokens.some(([name, type, row]) =>
            name === "patt" && type === "keyword" && row === line), text);
    }
    const field = structural.getText().indexOf("horizontal: (let mut: i32)");
    const fieldLine = structural.positionAt(field).line;
    assert.ok(structuralTokens.some(([name, type, line]) =>
        name === "horizontal" && type === "property" && line === fieldLine));
    const closedPatternLine = structural.positionAt(structural.getText()
        .indexOf("patt struct { x: let")).line;
    assert.ok(structuralTokens.some(([name, type, line]) =>
        name === "x" && type === "property" && line === closedPatternLine));
    assert.ok(!structuralTokens.some(([name]) => name === "absent"));
    assert.equal(structuralTokens.filter(([name, type]) => name === "XField" && type === "islangPattern").length, 2);
    const fieldHover = await hoverAt(structural, field);
    assert.match(fieldHover, /Field selector/);
    assert.match(fieldHover, /let mut: i32/);
    const capture = structural.getText().indexOf("as field", field) + 3;
    assert.match(await hoverAt(structural, capture), /Capture · region/);
    const fieldTargets = await vscode.commands.executeCommand("vscode.executeDefinitionProvider",
        structural.uri, structural.positionAt(field));
    assert.ok(fieldTargets.some(link => (link.targetSelectionRange ?? link.range).start.line < fieldLine));
    const absent = structural.getText().indexOf("absent:");
    assert.match(await hoverAt(structural, absent), /Field unavailable/);

    const member = structural.getText().indexOf("horizontal = _ as alias_x");
    const memberLine = structural.positionAt(member).line;
    assert.ok(structuralTokens.some(([name, type, line]) =>
        name === "horizontal" && type === "property" && line === memberLine));
    const memberHover = await hoverAt(structural, member);
    assert.match(memberHover, /Member binding · region/);
    assert.match(memberHover, /alias_x/);
    const memberTargets = await vscode.commands.executeCommand("vscode.executeDefinitionProvider",
        structural.uri, structural.positionAt(member));
    assert.ok(memberTargets.some(link => (link.targetSelectionRange ?? link.range).start.line < memberLine));
    const missingBinding = structural.getText().indexOf("absent = _");
    assert.match(await hoverAt(structural, missingBinding), /Binding unavailable/);

    const indexCapture = structural.getText().indexOf("reading_index): i32");
    assert.match(await hoverAt(structural, indexCapture), /Index capture/);
    const tupleSelector = structural.getText().indexOf("enrolled: bool) = Meter");
    assert.match(await hoverAt(structural, tupleSelector), /Tuple selector/);
    const exprWord = structural.getText().indexOf("expr ((as left_expr)");
    const exprLine = structural.positionAt(exprWord).line;
    assert.ok(structuralTokens.some(([name, type, line]) =>
        name === "expr" && type === "keyword" && line === exprLine));
    assert.match(await hoverAt(structural, exprWord), /Expression pattern/);

    const sums = await open("examples/composite/sum_types.iss");
    const sumTokens = await tokensByName(sums);
    assert.ok(sumTokens.some(([name, type]) => name === "Reading" && type === "type"));
    assert.ok(sumTokens.some(([name, type]) => name === "value" && type === "variable"));
    assert.deepEqual(vscode.languages.getDiagnostics(sums.uri), []);

    const scalars = await open("examples/basics/scalar_values.iss");
    const scalarTokens = await tokensByName(scalars);
    for (const spelling of [
        "4_294_967_296", "18_446_744_073_709_551_615u64", "32_768i16", "1.2_5e+0_2",
    ]) {
        assert.ok(scalarTokens.some(([text, type]) => text === spelling && type === "number"),
            "Missing numeric highlighting for " + spelling);
    }

    const types = await open("lib/types.is");
    const formTokens = await tokensByName(types);
    for (const [name, type, count] of [
        ["Pair", "struct", 1], ["A", "type", 2], ["B", "type", 2],
        ["first", "property", 1], ["second", "property", 1], ["T", "type", 6],
        ["N", "islangConst", 2], ["Literal", "keyword", 1], ["Type", "keyword", 5],
    ]) {
        assert.equal(formTokens.filter(token => token[0] === name && token[1] === type).length,
            count, JSON.stringify(formTokens));
    }
    for (const variant of ["none", "some", "ok", "err"]) {
        assert.ok(formTokens.some(([name, type]) => name === variant && type === "enumMember"));
    }

    const primitive = await open("examples/isprim/field_access.isp");
    assert.ok((await tokensByName(primitive)).some(([name, type]) =>
        name === "x" && type === "property"));
    assert.deepEqual(vscode.languages.getDiagnostics(primitive.uri), []);

    const retained = await open("examples/comptime/constscope.iss");
    const retainedTokens = await tokensByName(retained);
    assert.equal(retainedTokens.filter(([name, type]) => name === "Build" && type === "islangConstscope").length, 2);

    const calls = await open("tests/language/calls.iss");
    const callTokens = await tokensByName(calls);
    const lineOf = source => calls.positionAt(calls.getText().indexOf(source)).line;
    for (const line of [lineOf("form CombineValues"), lineOf("form MakeAdder")]) {
        assert.equal(callTokens.filter(([name, type, at]) =>
            /^(:{2})?Kinds$/.test(name) && type === "namespace" && at === line).length, 2);
    }
    const prototypeStart = calls.positionAt(calls.getText().indexOf("use Renamed =")).line;
    const prototypeEnd = calls.positionAt(calls.getText().indexOf("assert(from_arrow")).line;
    for (const parameter of ["x", "y"]) {
        assert.equal(callTokens.filter(([name, type, line]) =>
            name === parameter && type === "parameter" &&
            line >= prototypeStart && line < prototypeEnd).length, 2);
    }

    const alias = await vscode.workspace.openTextDocument({
        language: "islang", content: "fn Step(n:i32):i32 { n } use alias = Step; alias(42)",
    });
    const aliasTokens = await tokensByName(alias);
    assert.equal(aliasTokens.filter(([name, type]) => name === "alias" && type === "function").length, 2);
    assert.equal(aliasTokens.filter(([name, type]) => name === "n" && type === "parameter").length, 2);
}

async function checkLanguageColors() {
    const document = await vscode.workspace.openTextDocument({
        language: "islang",
        content: [
            "use dynamic = 20 + 22;",
            "use fixed = const dynamic;",
            "use array = const [20,22];",
            "use alias = array;",
            "let mut state = fixed;",
            "use Location: ::Kinds::Place = state;",
            "use LocationPattern = patt mut _ = ...;",
            "state += alias[0];",
            "form Id<T: ::Kinds::Type>: ::Kinds::Type => T;",
            "use Scalar = Id<i32>;",
            "form Keep<X: type>: type => X;",
            "struct Packet { value: i32 };",
            "use Kept = Keep<Packet>;",
            "use Never = ()!;",
            "assert(state > fixed);",
            "assert_const<const Id<i32> == Id<Id<i32>>>;",
            "let mut bits = 8;",
            "bits >>= 1;",
            "assert((bits >> 1) == 2);",
            "assert((bits << 1) >= 4);",
            "assert(bits <= 4);",
            "bits <<= 1;",
            "use fit = i32;",
            "let is:fit = 42;",
            "assert(is == 42);",
        ].join("\n"),
    });
    const tokens = await tokensByName(document);
    const count = (name, type) => tokens.filter(item => item[0] === name && item[1] === type).length;
    for (const [name, expected] of [["fixed", 3], ["array", 2], ["alias", 2]]) {
        assert.equal(count(name, "islangConst"), expected, JSON.stringify(tokens));
    }
    assert.equal(count("dynamic", "variable"), 2, JSON.stringify(tokens));
    assert.equal(count("state", "variable"), 4, JSON.stringify(tokens));
    assert.equal(count("Place", "keyword"), 1);
    const place = document.positionAt(document.getText().indexOf("= ...") + 2);
    const placeHover = await vscode.commands.executeCommand("vscode.executeHoverProvider", document.uri, place);
    const placeDescription = placeHover.flatMap(item => item.contents)
        .map(content => content.value ?? content).join("\n").replaceAll("&nbsp;", " ");
    assert.match(placeDescription, /Writable place pattern/);
    for (const spelling of ["+", "+=", ">", ">>", ">>=", "<<", "<<=", ">=", "<="]) {
        assert.equal(count(spelling, "islangBuiltinOperator"), 1, JSON.stringify(tokens));
    }
    assert.equal(count("<", "islangBuiltinOperator"), 0, JSON.stringify(tokens));
    assert.equal(count("fit", "type"), 2, JSON.stringify(tokens));
    assert.equal(count("is", "variable"), 2, JSON.stringify(tokens));
    assert.equal(count("X", "type"), 1, "Declaration follows the form parameter constraint");
    assert.equal(count("X", "struct"), 1, "Body reference follows the instantiated entity");
    assert.equal(count("Never", "type"), 1);
    const never = document.positionAt(document.getText().indexOf("()!") + 2);
    const hover = await vscode.commands.executeCommand("vscode.executeHoverProvider", document.uri, never);
    const description = hover.flatMap(item => item.contents).map(content => content.value ?? content).join("\n");
    assert.match(description.replaceAll("&nbsp;", " "), /Type with no normal result/);
}

async function checkInspection() {
    const text = [
        "struct Packet { value:i32 }",
        "let p = Packet{40};",
        "use First = 1; use Second = 1;",
        "use Make = form<T: ::Kinds::Type>: ::Kinds::Type => struct { value:T };",
        "use Lift = form<>: ::Kinds::Form => Make;",
        "use Alias = Lift;",
        "p.value + 2 + Second",
    ].join("\n");
    const document = await vscode.workspace.openTextDocument({ content: text, language: "islang" });
    const hover = async (line, column) => {
        const hovers = await vscode.commands.executeCommand(
            "vscode.executeHoverProvider", document.uri, new vscode.Position(line, column),
        );
        return hovers.flatMap(item => item.contents).map(item => item.value ?? item)
            .join("\n").replaceAll("&nbsp;", " ");
    };
    const definition = async (doc, line, column) => {
        const links = await vscode.commands.executeCommand(
            "vscode.executeDefinitionProvider", doc.uri, new vscode.Position(line, column),
        );
        assert.equal(links.length, 1, JSON.stringify(links));
        return {
            uri: links[0].targetUri ?? links[0].uri,
            range: links[0].targetSelectionRange ?? links[0].range,
        };
    };

    const field = await hover(6, 4);
    assert.match(field, /value: i32/);
    assert.match(field, /\(p\.value \+ 2\): i32/);
    assert.match(field, /type Packet/);
    assert.ok(field.includes("```islang"), field);
    assert.match(await hover(6, 8), /\(p\.value \+ 2\): i32/);
    assert.match(await hover(5, 8), /struct 2\\?-form/);

    const fieldDef = await definition(document, 6, 4);
    assert.equal(fieldDef.range.start.line, 0);
    assert.equal(document.getText(fieldDef.range), "value");
    const aliasDef = await definition(document, 6, 16);
    assert.equal(document.getText(aliasDef.range), "Second");
    const parameter = document.lineAt(3).text.indexOf("value:T") + "value:".length;
    const parameterDef = await definition(document, 3, parameter);
    assert.equal(document.getText(parameterDef.range), "T");
    const tokens = await tokensByName(document);
    assert.ok(tokens.some(([name, type]) => name === "Alias" && type === "struct"));
    assert.ok(tokens.some(([name, type]) => name === "Lift" && type === "struct"));

    const repo = path.resolve(__dirname, "../../..");
    const batch = await vscode.workspace.openTextDocument(vscode.Uri.file(
        path.join(repo, "examples/library/batch_plan.iss")));
    const gcdLine = batch.getText().split("\n").findIndex(line => line.includes("Math::gcd"));
    const clampOffset = batch.getText().indexOf("::clamp") + 3;
    const clamp = await vscode.commands.executeCommand(
        "vscode.executeHoverProvider", batch.uri, batch.positionAt(clampOffset),
    );
    const clampText = clamp.flatMap(hover => hover.contents).map(item => item.value ?? item).join("\n");
    assert.ok(clampText.includes("fn Math::clamp(value: i32, lower: i32, upper: i32): i32"));
    assert.ok(!clampText.includes("assert(lower"));
    const gcd = await definition(batch, gcdLine, batch.lineAt(gcdLine).text.indexOf("gcd") + 1);
    assert.equal(path.normalize(gcd.uri.fsPath), path.join(repo, "lib", "math.is"));
    const math = await vscode.workspace.openTextDocument(gcd.uri);
    assert.equal(math.getText(gcd.range), "gcd");
    const module = await definition(batch, 0, batch.lineAt(0).text.indexOf("\"") + 2);
    assert.equal(module.uri.fsPath, gcd.uri.fsPath);

    const config = vscode.workspace.getConfiguration("islang.hover");
    const global = vscode.ConfigurationTarget.Global;
    const before = config.inspect("detail").globalValue;
    await config.update("detail", "summary", global);
    try {
        const summary = await hover(6, 4);
        assert.ok(!summary.includes("type Packet"));
        assert.ok(summary.includes("i32"));
    } finally {
        await config.update("detail", before, global);
    }
}

async function checkTokenHover() {
    const text = [
        "use x = 3; use y = 5;",
        "const folded = (x + 2) == y;",
        "assert(x == y);",
        "form Vector<T: ::Kinds::Type, N: ::Kinds::Literal>: ::Kinds::Type {",
        "    use length = const N + 1;",
        "    done T[length];",
        "}",
        "use Short = Vector<i32, 2>;",
        "use Long = Vector<i32, 7>;",
        "let mut cell = 42;",
        "let ro = &cell;",
        "let rw = cell^&mut;",
    ].join("\n");
    const doc = await vscode.workspace.openTextDocument({ content: text, language: "islang" });
    const hover = async (line, column) => {
        const result = await vscode.commands.executeCommand(
            "vscode.executeHoverProvider", doc.uri, new vscode.Position(line, column),
        );
        const content = result.flatMap(item => item.contents).map(item => item.value ?? item)
            .join("\n").replaceAll("&nbsp;", " ").replaceAll("\\#", "#");
        return { content, token: result[0]?.range && doc.getText(result[0].range) };
    };
    for (const [name, column, expected] of [["x", 16, 3], ["y", 26, 5]]) {
        const result = await hover(1, column);
        assert.equal(result.token, name);
        assert.match(result.content, /literal #\d+/);
        assert.ok(result.content.includes("const " + expected) && result.content.includes(name + ": i32"));
    }
    const eqColumn = doc.lineAt(1).text.indexOf("==");
    const first = await hover(1, eqColumn);
    assert.equal(first.token, "==");
    assert.deepEqual(await hover(1, eqColumn + 1), first);
    assert.match(first.content, /Equality comparison/);
    assert.match(first.content, /Expression #\d+/);
    assert.match(first.content, /\(\(x \+ 2\) == y\): bool/);
    assert.match(first.content, /Comptime evaluation[\s\S]*\btrue\b/);
    assert.ok(!(await hover(2, doc.lineAt(2).text.indexOf("=="))).content.includes("Comptime evaluation"));
    assert.match((await hover(1, doc.lineAt(1).text.indexOf("+"))).content,
        /Addition[\s\S]*\(x \+ 2\): i32[\s\S]*Comptime evaluation[\s\S]*\b5\b/);

    for (const line of [4, 5]) {
        const result = await hover(line, doc.lineAt(line).text.indexOf("length") + 1);
        assert.equal(result.token, "length");
        assert.match(result.content, /Compile-time expression binding/);
        assert.ok(result.content.includes("length = const N + 1"));
        assert.ok(!/literal #|i32 = [38]/.test(result.content), result.content);
    }
    for (const [line, size] of [[7, 3], [8, 8]]) {
        const result = await hover(line, doc.lineAt(line).text.indexOf(">"));
        assert.equal(result.token, ">");
        assert.match(result.content, /Form application/);
        assert.ok(result.content.includes("i32[" + size + "]"), result.content);
    }
    const readOnly = await hover(10, doc.lineAt(10).text.indexOf("&"));
    assert.match(readOnly.content, /Take a read-only address[\s\S]*i32\*/);
    const mutableAddress = await hover(11, doc.lineAt(11).text.indexOf("mut"));
    assert.equal(mutableAddress.token, "mut");
    assert.match(mutableAddress.content, /Take a mutable address[\s\S]*mut i32\*/);
    assert.ok((await tokensByName(doc)).some(([name, type, line]) =>
        name === "mut" && type === "keyword" && line === 11));
}

async function checkCategoryAndVariantHover() {
    const source = [
        "enum E { empty, number(i32) }",
        "use Alias: enum = E;",
        "use N: const = const 6 * 7;",
        "let item: Alias = Alias{ _.number = N };",
    ].join("\n");
    const document = await vscode.workspace.openTextDocument({ content: source, language: "islang" });
    const tokens = await tokensByName(document);
    assert.ok(tokens.some(([name, type, line]) => name === "number" && type === "enumMember" && line === 0));
    assert.ok(tokens.some(([name, type, line]) => name === "number" && type === "enumMember" && line === 3));
    assert.ok(tokens.some(([name, type, line]) => name === "const" && type === "keyword" && line === 2));
    assert.ok(!tokens.some(([name, type]) => [".", "::", ":", "=>"].includes(name) &&
        type === "islangBuiltinOperator"));

    const hover = async (line, spelling) => {
        const position = new vscode.Position(line, document.lineAt(line).text.indexOf(spelling));
        const result = await vscode.commands.executeCommand("vscode.executeHoverProvider", document.uri, position);
        return result.flatMap(item => item.contents).map(item => item.value ?? item)
            .join("\n").replaceAll("&nbsp;", " ");
    };
    const category = await hover(2, "const");
    assert.match(category, /Category constraint[\s\S]*literal/);
    const member = await hover(3, "number");
    assert.match(member, /enum variant[\s\S]*number: i32[\s\S]*Owner/);
    assert.equal((member.match(/number: i32/g) ?? []).length, 1);
    assert.match(await hover(2, "N"), /\*\*Value\*\*[\s\S]*const 42/);
}

async function checkCompletions() {
    const complete = async source => {
        const position = source.indexOf("|");
        const document = await vscode.workspace.openTextDocument({
            language: "islang", content: source.replace("|", ""),
        });
        const result = await vscode.commands.executeCommand(
            "vscode.executeCompletionItemProvider", document.uri, document.positionAt(position),
        );
        return result.items.filter(item => item.kind !== vscode.CompletionItemKind.Text)
            .map(item => item.label);
    };
    assert.deepEqual(await complete(
        "use S = space { pub use short = 42; use secret = 0; }; S::sh|"
    ), ["short"]);
    assert.deepEqual(await complete("struct Thing { item:i32 }; let value = Thing{42}; value.i|"),
        ["item"]);
    assert.deepEqual(await complete("struct Thing { item:i32 }; let value = Thing{_.|};"), ["item"]);
    assert.deepEqual(await complete(
        "struct Thing { item:i32 }; let values = [Thing{42}]; values[0].|"
    ), ["item"]);
    assert.deepEqual(await complete(
        "struct Thing { answer:i32 }; fn make():Thing { Thing{42} } make().|"
    ), ["answer"]);
    const local = await complete("let item = 42; { let inner = item; in|ner };");
    assert.ok(local.includes("inner"), JSON.stringify(local));
    assert.ok(!(await complete("in|; let inner = 42;")).includes("inner"));
}

async function checkImportCompletion() {
    const repo = path.resolve(__dirname, "../../..");
    const probeDir = path.join(repo, ".work", "probes");
    await fs.mkdir(probeDir, { recursive: true });
    const dir = await fs.mkdtemp(path.join(probeDir, "vscode-completion-"));
    const entry = path.join(dir, "example.iss");
    try {
        await fs.writeFile(entry, "let x = cei");
        const document = await vscode.workspace.openTextDocument(vscode.Uri.file(entry));
        const position = document.positionAt(document.getText().length);
        const choices = await vscode.commands.executeCommand(
            "vscode.executeCompletionItemProvider", document.uri, position);
        const mathModule = path.relative(dir, path.join(repo, "lib", "math.is"))
            .split(path.sep).join("/");
        const item = choices.items.find(candidate => candidate.label.label === "ceil_div" &&
            candidate.label.description === mathModule);
        assert.ok(item, JSON.stringify(choices.items.map(candidate => candidate.label)));
        assert.equal(item.insertText, "math::ceil_div");
        assert.match(item.additionalTextEdits[0].newText, /use math = mod .*lib\/math\.is/);
    } finally {
        await fs.unlink(entry);
        await fs.rmdir(dir);
    }
}

async function checkSignaturesAndLabels() {
    const content = [
        "form Combine<A: ::Kinds::Literal; B: ::Kinds::Literal> => const A * 10 + B;",
        "fn Add(left:i32; right:i32) => left + right;",
        "let result = @out { done:@out 42; };",
        "Add(20; ",
    ].join("\n");
    const document = await vscode.workspace.openTextDocument({ content, language: "islang" });
    const signatures = await vscode.commands.executeCommand("vscode.executeSignatureHelpProvider",
        document.uri, document.positionAt(content.length));
    assert.equal(signatures?.activeParameter, 0);
    assert.match(signatures.signatures[0].label, /Add\(right: i32\): i32/);
    const hover = await vscode.commands.executeCommand("vscode.executeHoverProvider",
        document.uri, new vscode.Position(0, 8));
    const contents = hover.flatMap(item => item.contents).map(item => item.value ?? item).join("\n");
    assert.ok(contents.includes("form Combine<A: const>: form"), contents);
    const reference = document.lineAt(2).text.lastIndexOf("@out") + 2;
    const labels = await vscode.commands.executeCommand("vscode.executeDefinitionProvider",
        document.uri, new vscode.Position(2, reference));
    const definition = labels[0]?.targetSelectionRange ?? labels[0]?.range;
    assert.equal(document.getText(definition), "out");
    assert.ok(definition.start.character < reference);
}

async function checkExpressionPreview() {
    const directory = await fs.mkdtemp(path.join(os.tmpdir(), "islang-region-hover-"));
    const file = path.join(directory, "regions.iss");
    const source = [
        "let mut state = 20;",
        "fn initial(): i32 => 20;",
        "use Store = const { let mut x = initial(); done x = x + 22; };",
        "use External = const { done state = state + 22; };",
        "assert(Store == 42);",
        "assert(External == 42);",
    ].join("\n");
    try {
        await fs.writeFile(file, source);
        const document = await vscode.workspace.openTextDocument(file);
        const hover = async (line, word) => {
            const column = document.lineAt(line).text.indexOf(word);
            const hovers = await vscode.commands.executeCommand(
                "vscode.executeHoverProvider", document.uri, new vscode.Position(line, column),
            );
            return hovers.flatMap(item => item.contents).map(item => item.value ?? item).join("\n");
        };
        for (const line of [2, 4]) {
            const store = await hover(line, "Store");
            assert.match(store, /Store: i32/);
            assert.match(store, /let mut x: i32 = initial\(\) in\n    x = x \+ 22/);
            assert.doesNotMatch(store, /const \{ |const 42/);
        }
        const external = await hover(5, "External");
        assert.match(external, /state = state \+ 22/);
        assert.doesNotMatch(external, /let mut state/);
        const link = external.match(/\[state\]\(command:vscode\.open\?([^)]*)\)/);
        assert.ok(link, external);
        const [location] = JSON.parse(decodeURIComponent(link[1]));
        await vscode.commands.executeCommand("vscode.open", vscode.Uri.from(location));
        const editor = await waitFor(() => {
            const active = vscode.window.activeTextEditor;
            return active?.document === document && document.getText(active.selection) === "state" && active;
        });
        assert.equal(editor.selection.start.line, 0);
    } finally {
        if (vscode.window.activeTextEditor?.document.uri.fsPath === file)
            await vscode.commands.executeCommand("workbench.action.closeActiveEditor");
        await fs.rm(directory, { recursive: true, force: true, maxRetries: 8 });
    }
}

async function checkAnalysisScheduling(document) {
    const analysis = new Analysis({});
    let starts = 0;
    analysis.analyzeDocument = async (_document, job) => {
        starts++;
        job.state = { status: "ready", version: job.version };
    };
    try {
        analysis.schedule(document, 60_000);
        const background = analysis.request(document, { interactive: false });
        assert.equal(starts, 0);
        const interaction = analysis.request(document);
        assert.equal(interaction, background);
        assert.equal((await interaction).status, "ready");
        assert.equal(starts, 1);
    } finally {
        analysis.dispose();
    }
}

async function run() {
    const startupPath = process.env.ISLANG_TEST_STARTUP_FILE;
    if (startupPath) {
        const uri = vscode.Uri.file(startupPath);
        for (let opened = 0; opened < 2; opened++) {
            const document = await vscode.workspace.openTextDocument(uri);
            await vscode.window.showTextDocument(document);
            await waitFor(() => vscode.languages.getDiagnostics(document.uri)
                .some(item => item.message.includes("unknown name 'missing_startup_value'")));
            assert.ok((await tokensByName(document)).some(([name, kind]) =>
                name === "startup_color" && kind === "variable"));
            await vscode.commands.executeCommand("workbench.action.closeActiveEditor");
        }
    }

    const extension = vscode.extensions.getExtension("invefa.islang");
    assert.ok(extension);
    await extension.activate();

    const source = 'struct S { value:i32 };\r\nlet 物 = S{42};\r\nlet text = "😀"; 物.value';
    const document = await vscode.workspace.openTextDocument({ language: "islang", content: source });
    await checkAnalysisScheduling(document);
    const editor = await vscode.window.showTextDocument(document);
    const position = document.positionAt(document.getText().lastIndexOf("value") + 1);
    const hovers = await vscode.commands.executeCommand(
        "vscode.executeHoverProvider", document.uri, position,
    );
    const hoverText = hovers.flatMap(hover => hover.contents).map(item =>
        typeof item === "string" ? item : item.value);
    assert.ok(hoverText.some(text =>
        text.replaceAll("&nbsp;", " ").includes("field position") && text.includes("i32")),
        JSON.stringify(hoverText));

    const symbols = await vscode.commands.executeCommand(
        "vscode.executeDocumentSymbolProvider", document.uri,
    );
    const structure = symbols.find(symbol => symbol.name === "S");
    assert.ok(structure.children.some(symbol => symbol.name === "value"));
    assert.ok(symbols.some(symbol => symbol.name === "物"));

    const tokens = await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    );
    assert.ok(tokens?.data.length >= 5);
    await vscode.commands.executeCommand("islang.showAnalysis");

    // A block comment invalidates tokens on the following lines immediately.
    assert.ok(await editor.edit(edit => edit.insert(new vscode.Position(1, 0), "/*\r\n")));
    await waitFor(() => vscode.languages.getDiagnostics(document.uri)
        .some(item => item.message.includes("unterminated block comment")));
    const duringError = await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    );
    assert.ok(duringError.data.length < tokens.data.length);
    assert.ok(await editor.edit(edit => edit.delete(new vscode.Range(1, 0, 2, 0))));
    await waitFor(() => !vscode.languages.getDiagnostics(document.uri).length);

    const sourceRange = new vscode.Range(0, 0, document.lineCount - 1,
        document.lineAt(document.lineCount - 1).text.length);
    const invalid = 'let text = "😀";\r\nlet n:i32; n';
    assert.ok(await editor.edit(edit => edit.replace(sourceRange, invalid)));
    const problems = await waitFor(() => {
        const diagnostics = vscode.languages.getDiagnostics(document.uri);
        return diagnostics.length && diagnostics;
    });
    assert.equal(problems[0].source, "isc");
    assert.equal(problems[0].code, "project");
    assert.equal(document.getText(problems[0].range), "n");

    assert.ok(await editor.edit(edit => edit.insert(new vscode.Position(0, 0), "// ")));
    assert.ok(!(await tokensByName(document)).some(([name]) => name === "text"));
    await waitFor(() => vscode.languages.getDiagnostics(document.uri)
        .some(item => item.code === "project"));

    assert.ok(await editor.edit(edit => edit.replace(
        new vscode.Range(1, 0, 1, document.lineAt(1).text.length), "42",
    )));
    await waitFor(() => !vscode.languages.getDiagnostics(document.uri).length);

    // Successful semantic tokens must describe the new snapshot after a failed edit.
    assert.ok((await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    )).data.length >= 5);
    const privateSource = "use S = space { use hidden = 42; }; S::hidden";
    const privateDoc = await vscode.workspace.openTextDocument({
        language: "islang", content: privateSource,
    });
    assert.deepEqual(vscode.languages.getDiagnostics(privateDoc.uri), []);
    await vscode.window.showTextDocument(privateDoc);
    const privateError = await waitFor(() => vscode.languages.getDiagnostics(privateDoc.uri)
        .find(item => item.message === "member 'hidden' is private"));
    assert.equal(privateDoc.getText(privateError.range), "hidden");
    const [declaration] = privateError.relatedInformation;
    assert.equal(declaration.location.uri.toString(), privateDoc.uri.toString());
    assert.equal(privateDoc.offsetAt(declaration.location.range.start), privateSource.indexOf("hidden"));
    assert.match(declaration.message, /'pub'/);

    await checkModules();
    await checkExamples();
    await checkLanguageColors();
    await checkInspection();
    await checkExpressionPreview();
    await checkTokenHover();
    await checkCategoryAndVariantHover();
    await checkCompletions();
    await checkImportCompletion();
    await checkSignaturesAndLabels();
    console.log("islang extension host: hover, outline, semantic tokens, view and live diagnostics passed.");
    if (process.env.ISLANG_TEST_RESULT) {
        await fs.writeFile(process.env.ISLANG_TEST_RESULT, "passed\n");
    }
}

module.exports = { run };
