// Finds the anvil-lsp executable, so that a normal checkout or install needs no
// settings. Free of any 'vscode' import, so the tests can run it in plain Node.

import * as fs from 'fs';
import * as path from 'path';

const executable = process.platform === 'win32' ? 'anvil-lsp.exe' : 'anvil-lsp';

function isFile(candidate: string): boolean {
    try {
        return fs.statSync(candidate).isFile();
    } catch {
        return false;
    }
}

/// Looks at the `anvil.serverPath` setting if there is one; otherwise in the build
/// directory of an Anvil checkout open in the editor, then on PATH.
export function findServer(
    configured: string,
    workspaceFolders: string[],
    searchPath: string = process.env.PATH ?? ''
): string | undefined {
    if (configured !== '') {
        const resolved = configured.replace('${workspaceFolder}', workspaceFolders[0] ?? '.');
        return isFile(resolved) ? resolved : undefined;
    }
    const directories = [
        ...workspaceFolders.map((folder) => path.join(folder, 'build', 'compiler')),
        ...searchPath.split(path.delimiter).filter((directory) => directory !== ''),
    ];
    return directories.map((directory) => path.join(directory, executable)).find(isFile);
}
