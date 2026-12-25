// The extension: highlighting and snippets are declared in package.json; this starts
// the language server, anvil-lsp, which does everything else.

import { commands, ExtensionContext, window, workspace } from 'vscode';
import { LanguageClient } from 'vscode-languageclient/node';
import { findServer } from './findServer';

let client: LanguageClient | undefined;

async function start(): Promise<void> {
    await client?.stop();
    client = undefined;

    const configured = workspace.getConfiguration('anvil').get<string>('serverPath', '');
    const folders = (workspace.workspaceFolders ?? []).map((folder) => folder.uri.fsPath);
    const command = findServer(configured, folders);
    if (command === undefined) {
        const choice = await window.showWarningMessage(
            configured !== ''
                ? `Anvil: there is no language server at '${configured}'.`
                : 'Anvil: anvil-lsp was not found. Put the directory with the Anvil tools on ' +
                      'your PATH for errors, hover and completion.',
            'Open Settings'
        );
        if (choice === 'Open Settings') {
            await commands.executeCommand('workbench.action.openSettings', 'anvil.serverPath');
        }
        return;
    }

    client = new LanguageClient(
        'anvil',
        'Anvil Language Server',
        { command },
        {
            documentSelector: [
                { scheme: 'file', language: 'anvil' },
                { scheme: 'untitled', language: 'anvil' },
            ],
            synchronize: { fileEvents: workspace.createFileSystemWatcher('**/{*.anv,anvil.toml}') },
        }
    );
    await client.start();
}

export async function activate(context: ExtensionContext): Promise<void> {
    context.subscriptions.push(
        commands.registerCommand('anvil.restartServer', start),
        workspace.onDidChangeConfiguration((change) => {
            if (change.affectsConfiguration('anvil.serverPath')) {
                void start();
            }
        })
    );
    await start();
}

export function deactivate(): Thenable<void> | undefined {
    return client?.stop();
}
