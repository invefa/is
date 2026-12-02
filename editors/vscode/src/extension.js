"use strict";

const vscode = require("vscode");
const { Analysis, islang } = require("./analysis");
const { AnalysisTree, reveal } = require("./tree");
const { Problems } = require("./problems");
const providers = require("./providers");
const { completions, signatureHelp, probeSource } = require("./completion");
const { moduleCompletions } = require("./modules");

function activate(context) {
    const analysis = new Analysis(context);
    const problems = new Problems();
    const tree = new AnalysisTree(analysis);
    const selector = { language: islang };
    const repaint = new vscode.EventEmitter();
    const sources = vscode.workspace.createFileSystemWatcher("**/*.is");

    const ready = async (document, token) => {
        const version = document.version;
        while (!token.isCancellationRequested && version === document.version &&
               document.languageId === islang) {
            const state = await analysis.request(document);
            if (state) {
                return !token.isCancellationRequested && state.status === "ready" &&
                    state.version === document.version ? state : undefined;
            }
            // A dependency refresh may replace the request without editing this document.
        }
        return undefined;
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
        analysis, problems, tree, repaint, sources,
        sources.onDidCreate(refresh),
        sources.onDidChange(refresh),
        sources.onDidDelete(refresh),
        vscode.workspace.onDidSaveTextDocument(document => {
            if (document.languageId === islang) {
                refresh();
            }
        }),
        vscode.window.createTreeView("islang.analysis", { treeDataProvider: tree }),
        analysis.onDidChange(document => {
            problems.update(document, analysis.peek(document));
            // VS Code requests new tokens on edits. For a compiler/configuration change
            // an already analyzed document may also need repainting.
            if (analysis.peek(document)?.status === "ready") {
                repaint.fire(undefined);
            }
        }),
        vscode.workspace.onDidOpenTextDocument(document => analysis.schedule(document, 0)),
        vscode.workspace.onDidChangeTextDocument(event => {
            if (event.document.languageId === islang && event.contentChanges.length) {
                analysis.edit(event);
            }
        }),
        vscode.workspace.onDidCloseTextDocument(document => {
            if (document.languageId === islang) {
                analysis.close(document);
                problems.update(document);
            }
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
                analysis.schedule(editor.document, 0);
            }
        }),
        vscode.languages.registerHoverProvider(selector, {
            async provideHover(document, position, token) {
                const state = await ready(document, token);
                return state && providers.hover(document, position, state);
            },
        }),
        vscode.languages.registerCompletionItemProvider(selector, {
            async provideCompletionItems(document, position, token) {
                const state = await ready(document, token);
                if (!state) return [];
                const items = completions(document, position, state);
                if (token.isCancellationRequested) return items;
                const source = probeSource(document, position);
                if (!source) {
                    const version = document.version;
                    const modules = await moduleCompletions(document, position, state, analysis, token);
                    return version === document.version && !token.isCancellationRequested ?
                        [...items, ...modules] : [];
                }
                if (items.length) return items;
                const version = document.version;
                const probed = await analysis.probe(document, source, token);
                return probed && version === document.version && !token.isCancellationRequested
                    ? completions(document, position, probed) : items;
            },
        }, ".", ":"),
        vscode.languages.registerSignatureHelpProvider(selector, {
            async provideSignatureHelp(document, position, token) {
                const state = await ready(document, token);
                return state && signatureHelp(document, position, state);
            },
        }, "(", "<", ",", ";"),
        vscode.languages.registerDefinitionProvider(selector, {
            async provideDefinition(document, position, token) {
                const state = await ready(document, token);
                return state && providers.definitions(document, position, state);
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
                if (!analysis.tokens(document).length) {
                    await ready(document, token);
                }
                if (!token.isCancellationRequested) {
                    return providers.semanticTokens(document, analysis.tokens(document));
                }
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
            if (version !== undefined && document.version !== version) {
                return;
            }
            const editor = await vscode.window.showTextDocument(document);
            editor.selection = new vscode.Selection(range.start, range.end);
            editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport);
        }),
    );

    const visible = new Set(vscode.window.visibleTextEditors.map(editor => editor.document));
    for (const document of vscode.workspace.textDocuments) {
        analysis.schedule(document, visible.has(document) ? 0 : undefined);
    }
}

module.exports = { activate };
