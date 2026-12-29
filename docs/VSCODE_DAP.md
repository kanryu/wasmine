# WasmMine VS Code DAP integration

The repository contains a small VS Code extension in `tools/vscode-wasmine`.
It starts `wasmine --dap` as a stdio debug adapter and selects the first
existing executable from `build-dap2/wasmine.exe`, `build/wasmine.exe`, or the
POSIX equivalent.

## Build and install

Build the DAP-enabled target:

```text
cmake -S . -B build-dap2 -DWASMINE_ENABLE_DAP=ON
cmake --build build-dap2
```

In VS Code, run `Developer: Install Extension from Location...` and select
`tools/vscode-wasmine`. Alternatively, use the directory as an extension
development folder and reload the VS Code window after changing the extension.

## Launch configuration

The launch configuration accepts:

- `program`: the Wasm module path;
- `entry`: the exported function, defaulting to `_start`;
- `sourceRoot`: the directory used to resolve relative DWARF source paths.

The repository example is in `.vscode/launch.json`:

```json
{
  "type": "wasmine",
  "request": "launch",
  "name": "WasmMine: debug_min",
  "program": "${workspaceFolder}/build/fixtures/debug_min.wasm",
  "entry": "debug_answer",
  "sourceRoot": "${workspaceFolder}/tests/fixtures"
}
```

## Smoke test

Open the repository folder, open `tests/fixtures/debug_min.c`, select
`WasmMine: debug_min`, and press `F5`. The expected result is:

1. `debug_min.wasm` launches through the stdio DAP adapter;
2. execution stops in `debug_min.c` at `return value;`;
3. Call Stack contains `debug_answer(void)`;
4. the Locals scope and source highlight are visible;
5. `next`, `stepIn`, `stepOut`, and `continue` update the source location.

The same flow is covered by the fixtures `debug_struct.c`, `debug_nested.c`,
`debug_array.c`, and `debug_pointer_struct.c`. The latter fixtures exercise
structure values, nested structures, array element expansion, pointer
expansion, and `ptr->field` evaluation.

## Implemented DAP requests

The adapter implements `initialize`, `launch`, `configurationDone`,
`setBreakpoints`, `threads`, `stackTrace`, `scopes`, `variables`, `evaluate`,
`readMemory`, `continue`, `next`, `stepIn`, `stepOut`, `disconnect`, and
`terminate`.

`variablesReference` values from `1001` are frame-local scopes. Values from
`200000` are transient expansion references for structures, arrays, and valid
structure/array pointees. Expansion references are reset at every stop.
`readMemory.data` is Base64 as required by DAP. `evaluate` supports integer
arithmetic, `.`, `->`, and non-negative `[index]` access.

## Packaging

The extension is dependency-free at runtime. To create a VSIX, install the
VS Code Extension Manager (`vsce`) and run:

```text
cd tools/vscode-wasmine
vsce package
```

The `.vscodeignore` file excludes repository build products and test fixtures
from the package. The resulting VSIX contains only the extension manifest,
adapter factory, and documentation needed to start the already-built
`wasmine` executable.
