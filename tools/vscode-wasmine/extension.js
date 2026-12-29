const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

function findAdapter(workspaceFolder) {
  const candidates = [
    path.join(workspaceFolder, 'build-dap2', 'wasmine.exe'),
    path.join(workspaceFolder, 'build', 'wasmine.exe'),
    path.join(workspaceFolder, 'build-dap2', 'wasmine')
  ];
  return candidates.find((candidate) => fs.existsSync(candidate));
}

class WasmineAdapterFactory {
  createDebugAdapterDescriptor(session) {
    const folder = session.workspaceFolder;
    const workspaceFolder = folder ? folder.uri.fsPath : process.cwd();
    const executable = findAdapter(workspaceFolder);
    if (!executable) {
      throw new Error('wasmine executable was not found in build-dap2 or build');
    }
    return new vscode.DebugAdapterExecutable(executable, ['--dap'], {
      cwd: workspaceFolder
    });
  }
}

function activate(context) {
  const factory = new WasmineAdapterFactory();
  context.subscriptions.push(
    vscode.debug.registerDebugAdapterDescriptorFactory('wasmine', factory)
  );
}

function deactivate() {}

module.exports = { activate, deactivate };
