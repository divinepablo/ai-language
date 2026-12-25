// The Anvil language server.
//
// Diagnostics come from the real compiler: the buffer is written to a temp
// file and `anvilc --check --diagnostics=json` reports what parse + sema
// found. --check deliberately stops before MIR lowering, so features that
// type-check but don't code-generate yet never show false errors here.
// Symbols/completion/hover are computed lexically in the server — cheap,
// robust, and replaceable once the compiler grows a query mode.

import {
    createConnection,
    TextDocuments,
    ProposedFeatures,
    Diagnostic,
    DiagnosticSeverity,
    InitializeParams,
    InitializeResult,
    TextDocumentSyncKind,
    CompletionItem,
    CompletionItemKind,
    InsertTextFormat,
    Hover,
    MarkupKind,
    DocumentSymbol,
    SymbolKind,
    Range,
    DiagnosticRelatedInformation,
    Location,
} from 'vscode-languageserver/node';
import { TextDocument } from 'vscode-languageserver-textdocument';
import { execFile } from 'child_process';
import * as crypto from 'crypto';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import { fileURLToPath, pathToFileURL } from 'url';

const connection = createConnection(ProposedFeatures.all);
const documents = new TextDocuments(TextDocument);

let compilerPath = 'anvilc';
let workspaceRoot: string | undefined;
let warnedMissingCompiler = false;

/// VS Code does not substitute variables in arbitrary settings, so support
/// `${workspaceFolder}` here — it lets a repo pin the setting to its own
/// build output in committed workspace settings.
function resolveCompilerPath(configured: string): string {
    return configured.replace('${workspaceFolder}', workspaceRoot ?? '.');
}

// ---------------------------------------------------------------------------
// Static language data (kept in sync with LANGUAGE_REFERENCE.md)
// ---------------------------------------------------------------------------

const KEYWORD_DOCS: Record<string, string> = {
    module: 'Declares which module this file belongs to. Must be the first declaration.\n```anvil\nmodule geometry\n```',
    use: 'Imports a module. Must appear before other declarations.\n```anvil\nuse std.io\n```',
    fn: 'Function definition, bound with `::`.\n```anvil\nadd :: fn(a: i32, b: i32) -> i32 {\n    return a + b\n}\n```',
    struct: 'Nominal product type (C-compatible layout).\n```anvil\nPoint :: struct {\n    x: i32\n    y: i32\n}\n```',
    choice: 'Tagged union: a discriminant plus optional payload per case, inspected with `match`.\n```anvil\nShape :: choice {\n    Circle(radius: f64)\n    Empty\n}\n```',
    extern: 'Declares a foreign function with the platform C calling convention.\n```anvil\nputs :: extern fn(s: ^u8) -> i32\n```',
    cast: 'The only conversion form: `cast(T, expr)`. Numeric↔numeric, pointer↔pointer, pointer↔usize/isize.',
    return: 'Returns from the current function, with a value if the function declares a return type.',
    if: 'Conditional. The condition must be `bool`; braces are mandatory, parentheses are not used.',
    else: "Alternative branch. Must sit on the same line as the preceding `}` (`} else {`).",
    while: 'Loop while a `bool` condition holds.',
    for: 'Range loop over a half-open range.\n```anvil\nfor i in 0..n {\n    total += i\n}\n```',
    in: 'Separates the loop variable from the range in a `for` loop.',
    match: 'Pattern dispatch over an integer or `choice` value. Integer matches need a `_` arm; choice matches must cover every case or include `_`.',
    break: 'Exits the innermost loop.',
    continue: 'Skips to the next iteration of the innermost loop.',
    true: 'Boolean literal.',
    false: 'Boolean literal.',
};

const TYPE_DOCS: Record<string, string> = {
    i8: 'Signed 8-bit integer (two’s complement).',
    i16: 'Signed 16-bit integer (two’s complement).',
    i32: 'Signed 32-bit integer (two’s complement). The default type of integer literals.',
    i64: 'Signed 64-bit integer (two’s complement).',
    u8: 'Unsigned 8-bit integer. Also the type of character literals.',
    u16: 'Unsigned 16-bit integer.',
    u32: 'Unsigned 32-bit integer.',
    u64: 'Unsigned 64-bit integer.',
    f32: 'IEEE-754 single-precision float.',
    f64: 'IEEE-754 double-precision float. The default type of float literals.',
    bool: 'Boolean: `true` or `false`. Conditions must be exactly `bool`.',
    usize: 'Pointer-width unsigned integer (target-dependent size).',
    isize: 'Pointer-width signed integer (target-dependent size).',
};

const SNIPPETS: { label: string; detail: string; insert: string }[] = [
    {
        label: 'fn',
        detail: 'Function definition',
        insert: '${1:name} :: fn(${2}) -> ${3:i32} {\n\t$0\n}',
    },
    {
        label: 'extern fn',
        detail: 'Foreign function declaration',
        insert: '${1:name} :: extern fn(${2}) -> ${3:i32}',
    },
    {
        label: 'struct',
        detail: 'Struct definition',
        insert: '${1:Name} :: struct {\n\t${2:field}: ${3:i32}\n}',
    },
    {
        label: 'choice',
        detail: 'Tagged union definition',
        insert: '${1:Name} :: choice {\n\t${2:Case}\n}',
    },
    { label: 'if', detail: 'If statement', insert: 'if ${1:cond} {\n\t$0\n}' },
    { label: 'ifelse', detail: 'If/else statement', insert: 'if ${1:cond} {\n\t$2\n} else {\n\t$0\n}' },
    { label: 'while', detail: 'While loop', insert: 'while ${1:cond} {\n\t$0\n}' },
    { label: 'for', detail: 'Range loop', insert: 'for ${1:i} in ${2:0}..${3:n} {\n\t$0\n}' },
    { label: 'match', detail: 'Match statement', insert: 'match ${1:value} {\n\t${2:_} -> {\n\t\t$0\n\t}\n}' },
];

// ---------------------------------------------------------------------------
// Diagnostics via anvilc
// ---------------------------------------------------------------------------

interface CompilerPosition {
    file?: string;
    line?: number;
    col?: number;
    endLine?: number;
    endCol?: number;
}

interface CompilerNote extends CompilerPosition {
    message: string;
}

interface CompilerDiagnostic extends CompilerPosition {
    severity: 'error' | 'warning' | 'note';
    code?: string; // "E0300"; see DIAGNOSTICS.md
    message: string;
    notes?: CompilerNote[];
    help?: string[];
}

function tempPathFor(uri: string): string {
    const hash = crypto.createHash('sha1').update(uri).digest('hex').slice(0, 16);
    return path.join(os.tmpdir(), `anvil-lsp-${hash}.anv`);
}

function severityOf(diag: CompilerDiagnostic): DiagnosticSeverity {
    switch (diag.severity) {
        case 'warning':
            return DiagnosticSeverity.Warning;
        case 'note':
            return DiagnosticSeverity.Information;
        default:
            return DiagnosticSeverity.Error;
    }
}

/// The headline plus any suggested fixes, one per line.
function messageOf(diag: CompilerDiagnostic): string {
    return [ diag.message, ...(diag.help ?? []).map((help) => `help: ${help}`) ].join('\n');
}

function rangeOf(position: CompilerPosition): Range {
    if (position.line === undefined || position.col === undefined) {
        return Range.create(0, 0, 0, 1);
    }
    const startLine = position.line - 1;
    const startChar = position.col - 1;
    let endLine = (position.endLine ?? position.line) - 1;
    let endChar = (position.endCol ?? position.col) - 1;
    if (endLine < startLine || (endLine === startLine && endChar <= startChar)) {
        endLine = startLine;
        endChar = startChar + 1;
    }
    return Range.create(startLine, startChar, endLine, endChar);
}

/// Compiler notes ("previous declaration here") become LSP related
/// information, so the editor renders them as clickable secondary locations.
/// The buffer under edit lives in a temp file, so its path maps back to the
/// document's own URI; notes from imported modules keep their real paths.
function relatedInformation(
    notes: CompilerNote[] | undefined,
    documentUri: string,
    tempPath: string
): DiagnosticRelatedInformation[] | undefined {
    if (!notes || notes.length === 0) {
        return undefined;
    }
    const tempResolved = path.resolve(tempPath);
    return notes.map((note) => {
        let uri = documentUri;
        if (note.file && path.resolve(note.file) !== tempResolved) {
            try {
                uri = pathToFileURL(note.file).href;
            } catch {
                uri = documentUri;
            }
        }
        return DiagnosticRelatedInformation.create(
            Location.create(uri, rangeOf(note)),
            note.message
        );
    });
}

function validate(document: TextDocument): void {
    const tmp = tempPathFor(document.uri);
    try {
        fs.writeFileSync(tmp, document.getText(), 'utf8');
    } catch (err) {
        connection.console.error(`anvil: cannot write temp file: ${String(err)}`);
        return;
    }

    execFile(
        compilerPath,
        ['--check', '--diagnostics=json', tmp],
        { timeout: 15000, windowsHide: true },
        (error, stdout) => {
            if (error && (error as NodeJS.ErrnoException).code === 'ENOENT') {
                if (!warnedMissingCompiler) {
                    warnedMissingCompiler = true;
                    connection.window.showWarningMessage(
                        `Anvil: compiler not found at '${compilerPath}'. ` +
                            'Set the "anvil.compilerPath" setting to your anvilc binary.'
                    );
                }
                connection.sendDiagnostics({
                    uri: document.uri,
                    diagnostics: [
                        {
                            severity: DiagnosticSeverity.Warning,
                            range: Range.create(0, 0, 0, 1),
                            source: 'anvil',
                            message: `anvilc not found at '${compilerPath}'; set anvil.compilerPath`,
                        },
                    ],
                });
                return;
            }

            let parsed: { diagnostics?: CompilerDiagnostic[] };
            try {
                parsed = JSON.parse(stdout);
            } catch {
                connection.console.error(`anvil: unparseable compiler output: ${stdout}`);
                return;
            }

            const diagnostics: Diagnostic[] =
                (parsed.diagnostics ??
                 []).map((d) => ({
                             severity : severityOf(d),
                             range : rangeOf(d),
                             source : 'anvil',
                             code : d.code,
                             message : messageOf(d),
                             relatedInformation : relatedInformation(d.notes, document.uri, tmp),
                         }));
            connection.sendDiagnostics({ uri: document.uri, diagnostics });
        }
    );
}

const pendingValidation = new Map<string, NodeJS.Timeout>();

function scheduleValidation(document: TextDocument): void {
    const existing = pendingValidation.get(document.uri);
    if (existing !== undefined) {
        clearTimeout(existing);
    }
    pendingValidation.set(
        document.uri,
        setTimeout(() => {
            pendingValidation.delete(document.uri);
            validate(document);
        }, 250)
    );
}

// ---------------------------------------------------------------------------
// Document symbols (lexical scan of the name-first declaration grammar)
// ---------------------------------------------------------------------------

function symbolFor(
    name: string,
    kind: SymbolKind,
    lineNo: number,
    line: string,
    nameStart: number
): DocumentSymbol {
    const range = Range.create(lineNo, 0, lineNo, line.length);
    const selection = Range.create(lineNo, nameStart, lineNo, nameStart + name.length);
    return DocumentSymbol.create(name, undefined, kind, range, selection, []);
}

function documentSymbols(document: TextDocument): DocumentSymbol[] {
    const lines = document.getText().split(/\r?\n/);
    const symbols: DocumentSymbol[] = [];

    for (let i = 0; i < lines.length; i++) {
        const line = lines[i];
        let m: RegExpMatchArray | null;

        if ((m = line.match(/^(module|use)\s+([A-Za-z_][\w.]*)/))) {
            symbols.push(symbolFor(m[2], SymbolKind.Namespace, i, line, line.indexOf(m[2])));
            continue;
        }
        if ((m = line.match(/^([A-Za-z_]\w*)\s*::\s*(?:extern\s+)?fn\b/))) {
            symbols.push(symbolFor(m[1], SymbolKind.Function, i, line, 0));
            continue;
        }
        if ((m = line.match(/^([A-Za-z_]\w*)\s*::\s*(struct|choice)\b/))) {
            const isStruct = m[2] === 'struct';
            const parent = symbolFor(
                m[1],
                isStruct ? SymbolKind.Struct : SymbolKind.Enum,
                i,
                line,
                0
            );
            // Children: member lines until the closing unindented '}'.
            let j = i + 1;
            for (; j < lines.length && !/^\}/.test(lines[j]); j++) {
                const member = isStruct
                    ? lines[j].match(/^\s+([A-Za-z_]\w*)\s*:/)
                    : lines[j].match(/^\s+([A-Za-z_]\w*)/);
                if (member) {
                    parent.children!.push(
                        symbolFor(
                            member[1],
                            isStruct ? SymbolKind.Field : SymbolKind.EnumMember,
                            j,
                            lines[j],
                            lines[j].indexOf(member[1])
                        )
                    );
                }
            }
            parent.range = Range.create(i, 0, Math.min(j, lines.length - 1), 1);
            symbols.push(parent);
            continue;
        }
        if ((m = line.match(/^([A-Za-z_]\w*)\s*::(?!:)/))) {
            symbols.push(symbolFor(m[1], SymbolKind.Constant, i, line, 0));
            continue;
        }
        if ((m = line.match(/^([A-Za-z_]\w*)\s*(?::=|:(?!:))/))) {
            symbols.push(symbolFor(m[1], SymbolKind.Variable, i, line, 0));
        }
    }
    return symbols;
}

// ---------------------------------------------------------------------------
// Completion & hover
// ---------------------------------------------------------------------------

function completionItems(document: TextDocument | undefined): CompletionItem[] {
    const items: CompletionItem[] = [];

    for (const keyword of Object.keys(KEYWORD_DOCS)) {
        items.push({ label: keyword, kind: CompletionItemKind.Keyword });
    }
    for (const [name, doc] of Object.entries(TYPE_DOCS)) {
        items.push({
            label: name,
            kind: CompletionItemKind.Struct,
            detail: 'primitive type',
            documentation: doc,
        });
    }
    for (const snippet of SNIPPETS) {
        items.push({
            label: snippet.label,
            kind: CompletionItemKind.Snippet,
            detail: snippet.detail,
            insertText: snippet.insert,
            insertTextFormat: InsertTextFormat.Snippet,
            sortText: 'zz-' + snippet.label, // after exact keyword matches
        });
    }

    if (document) {
        const seen = new Set<string>();
        for (const match of document.getText().matchAll(/[A-Za-z_]\w*/g)) {
            const word = match[0];
            if (seen.has(word) || word in KEYWORD_DOCS || word in TYPE_DOCS) {
                continue;
            }
            seen.add(word);
            items.push({ label: word, kind: CompletionItemKind.Text });
        }
    }
    return items;
}

function wordAt(document: TextDocument, line: number, character: number): string | undefined {
    // Slice the line by offsets; offsetAt clamps past-the-end positions, and
    // LSP's uinteger cap makes "huge character" ranges invalid.
    const lineStart = document.offsetAt({ line, character: 0 });
    const lineEnd = document.offsetAt({ line: line + 1, character: 0 });
    const text = document.getText().slice(lineStart, lineEnd);
    for (const match of text.matchAll(/[A-Za-z_]\w*/g)) {
        const start = match.index ?? 0;
        if (start <= character && character <= start + match[0].length) {
            return match[0];
        }
    }
    return undefined;
}

// ---------------------------------------------------------------------------
// Wiring
// ---------------------------------------------------------------------------

connection.onInitialize((params: InitializeParams): InitializeResult => {
    const folderUri = params.workspaceFolders?.[0]?.uri ?? params.rootUri ?? undefined;
    if (folderUri?.startsWith('file:')) {
        try {
            workspaceRoot = fileURLToPath(folderUri);
        } catch {
            workspaceRoot = undefined;
        }
    }
    const options = params.initializationOptions as { compilerPath?: string } | undefined;
    if (options?.compilerPath) {
        compilerPath = resolveCompilerPath(options.compilerPath);
    }
    return {
        capabilities: {
            textDocumentSync: TextDocumentSyncKind.Incremental,
            completionProvider: {},
            hoverProvider: true,
            documentSymbolProvider: true,
        },
    };
});

connection.onDidChangeConfiguration((change) => {
    const settings = change.settings as { anvil?: { compilerPath?: string } } | undefined;
    const configured = settings?.anvil?.compilerPath;
    if (configured && resolveCompilerPath(configured) !== compilerPath) {
        compilerPath = resolveCompilerPath(configured);
        warnedMissingCompiler = false;
    }
    for (const document of documents.all()) {
        scheduleValidation(document);
    }
});

documents.onDidChangeContent((event) => scheduleValidation(event.document));

documents.onDidClose((event) => {
    connection.sendDiagnostics({ uri: event.document.uri, diagnostics: [] });
    try {
        fs.unlinkSync(tempPathFor(event.document.uri));
    } catch {
        // best effort
    }
});

connection.onCompletion((params) => completionItems(documents.get(params.textDocument.uri)));

connection.onHover((params): Hover | null => {
    const document = documents.get(params.textDocument.uri);
    if (!document) {
        return null;
    }
    const word = wordAt(document, params.position.line, params.position.character);
    if (!word) {
        return null;
    }
    const doc = KEYWORD_DOCS[word] ?? TYPE_DOCS[word];
    if (!doc) {
        return null;
    }
    return {
        contents: { kind: MarkupKind.Markdown, value: `**\`${word}\`** — ${doc}` },
    };
});

connection.onDocumentSymbol((params) => {
    const document = documents.get(params.textDocument.uri);
    return document ? documentSymbols(document) : [];
});

documents.listen(connection);
connection.listen();
