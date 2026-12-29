# WasmMine Debug

This extension starts the repository's `wasmine --dap` executable as a stdio
Debug Adapter Protocol server.

The adapter executable is searched in this order relative to the workspace:

1. `build-dap2/wasmine.exe`;
2. `build/wasmine.exe`;
3. `build-dap2/wasmine`.

Build the executable with `-DWASMINE_ENABLE_DAP=ON`, install this directory as
a VS Code extension, and use a launch configuration with `program`, `entry`,
and optional `sourceRoot` properties. See `docs/VSCODE_DAP.md` in the
repository for the complete smoke test and supported DAP requests.
