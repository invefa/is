"use strict";

const vscode = require("vscode");
const { Analysis, islang } = require("./analysis");
const { AnalysisTree, reveal } = require("./tree");
const providers = require("./providers");

function activate(context) {
    const analysis = new Analysis(context);
    const problems = vscode.languages.createDiagnosticCollection("islang");
    const tree = new AnalysisTree(analysis);
    const selector = { language: islang };
    const repaint = new vscode.EventEmitter();

    const ready = async (document, token) => {
        if (token.isCancellationRequested) {
            return undefined;
        }
        const state = await analysis.request(document);
        return !token.isCancellationRequested && state?.status === "ready" &&
            state.version === document.version ? state : undefined;
    };

    function refresh() {
        for (const document of vscode.workspace.textDocuments) {
            if (document.languageId === islang) {
                analysis.forget(document);
                analysis.schedule(document);
            }
        }
    }

    context.subscriptions.push(
        analysis, problems, tree, repaint,
        vscode.window.createTreeView("islang.analysis", { treeDataProvider: tree }),
        analysis.onDidChange(document => {
            problems.set(document.uri, providers.diagnostics(document, analysis.peek(document)));
            // VS Code requests new tokens on edits. For a compiler/configuration change
            // an already analyzed document may also need repainting.
            if (analysis.peek(document)?.status === "ready") {
                repaint.fire(undefined);
            }
        }),
        vscode.workspace.onDidOpenTextDocument(document => analysis.schedule(document)),
        vscode.workspace.onDidChangeTextDocument(event => {
            if (event.contentChanges.length) {
                analysis.schedule(event.document);
            }
        }),
        vscode.workspace.onDidCloseTextDocument(document => {
            analysis.forget(document);
            problems.delete(document.uri);
        }),
        vscode.workspace.onDidChangeConfiguration(event => {
            if (event.affectsConfiguration("islang.compilerPath")) {
                refresh();
            }
        }),
        vscode.workspace.onDidGrantWorkspaceTrust(refresh),
        vscode.window.onDidChangeActiveTextEditor(editor => {
            tree.refresh();
            if (editor) {
                analysis.schedule(editor.document);
            }
        }),
        vscode.languages.registerHoverProvider(selector, {
            async provideHover(document, position, token) {
                const state = await ready(document, token);
                return state && providers.hover(document, position, state);
            },
        }),
        vscode.languages.registerDocumentSymbolProvider(selector, {
            async provideDocumentSymbols(document, token) {
                const state = await ready(document, token);
                return state ? providers.symbols(document, state) : [];
            },
        }),
        vscode.languages.registerDocumentSemanticTokensProvider(selector, {
            onDidChangeSemanticTokens: repaint.event,
            async provideDocumentSemanticTokens(document, token) {
                const state = await ready(document, token);
                return state && providers.semanticTokens(document, state);
            },
        }, providers.legend),
        vscode.commands.registerCommand("islang.showAnalysis", async () => {
            const document = vscode.window.activeTextEditor?.document;
            if (document?.languageId !== islang) {
                await vscode.window.showInformationMessage("Open an islang file to view its analysis.");
                return;
            }
            void analysis.request(document);
            await vscode.commands.executeCommand("islang.analysis.focus");
        }),
        vscode.commands.registerCommand("islang.refreshAnalysis", refresh),
        vscode.commands.registerCommand(reveal, async (uri, version, range) => {
            const document = await vscode.workspace.openTextDocument(uri);
            if (document.version !== version) {
                return;
            }
            const editor = await vscode.window.showTextDocument(document);
            editor.selection = new vscode.Selection(range.start, range.end);
            editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport);
        }),
    );

    for (const document of vscode.workspace.textDocuments) {
        analysis.schedule(document);
    }
}

module.exports = { activate };
