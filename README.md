# wasmine


`wasmine` is a simple and intentionally small WebAssembly runtime written in
portable C11. It provides a lightweight way to execute a Wasm process inside
an application without depending on a large compiler or runtime framework.

The project is designed to give any host application, including a JavaScript
engine or an embedded application, the ability to load and execute WebAssembly
through a small C API. VM state is kept in explicit instance structures so the
runtime can be embedded without relying on mutable global VM state.

The primary goal of `wasmine` is source-level debugging of Wasm processes. It
preserves DWARF custom sections, maintains Wasm-native program counters, and
provides debugger integration through:

- GDB Remote Serial Protocol (RSP) for GDB and LLDB;
- Debug Adapter Protocol (DAP) for VS Code;
- DWARF line information, local locations, frame bases, and basic type graphs;
- source breakpoints, stepping, call-stack inspection, local variables,
  structure and array expansion, expression evaluation, and linear-memory
  inspection.

The first practical milestone is complete: a Wasm process can be launched and
debugged from VS Code without going through LLVM or LLDB. The RSP layer remains
available for debugger-oriented workflows, while the DAP layer provides a
direct path to an editor.

## Design

`wasmine` is a pure interpreter. It favors a small implementation and simple
builds over AOT or JIT execution speed. The runtime is organized into four
layers:

1. `wasm_core` — Wasm decoding, DWARF metadata, VM state, and interpretation;
2. `debug_rsp` — optional GDB/LLDB remote debugging;
3. `debug_dap` — optional stdio DAP server for VS Code and other DAP clients;
4. `pal` — platform abstraction for operating-system services.

The core is written in C11 with compiler extensions disabled. The project is
intended to remain portable across POSIX systems, Windows/MSVC, and MinGW-like
toolchains. Its small binary and dependency footprint also make it suitable as
a foundation for Wasm execution on embedded processors, subject to the memory
and instruction requirements of the target module.

## Build

The project uses CMake and also provides a small POSIX-oriented Makefile.

Build the core with the optional RSP layer:

```sh
cmake -S . -B build -DWASMINE_ENABLE_RSP=ON
cmake --build build
```

Build the VS Code DAP adapter:

```sh
cmake -S . -B build-dap2 -DWASMINE_ENABLE_DAP=ON
cmake --build build-dap2
```

Build the core without stdio-backed file loading:

```sh
cmake -S . -B build-no-stdio -DWASMINE_NO_STDIO=ON
cmake --build build-no-stdio
```

The `WASMINE_NO_STDIO` configuration is useful for hosts that provide Wasm
bytes through their own storage or for freestanding and embedded integrations.

## Continuous integration

GitHub Actions builds the core, RSP, and DAP configurations on Ubuntu and
macOS. The Linux job also builds the POSIX Makefile target, compiles the DWARF
fixtures with Clang, and runs the DAP, RSP, and command-line debugger smoke
tests.

## VS Code debugging

Build the DAP configuration, install `tools/vscode-wasmine` as a local VS Code
extension, and open the repository in VS Code. Select the `WasmMine: debug_min`
launch configuration and press `F5`.

The launch configuration supports:

- `program` — the Wasm module to execute;
- `entry` — the exported entry function, defaulting to `_start`;
- `sourceRoot` — the directory used to resolve relative DWARF source paths.

The expected smoke-test flow is:

1. launch a DWARF-enabled Wasm module;
2. stop at a source location;
3. inspect the Wasm call stack and local variables;
4. set breakpoints and use `continue`, `next`, `stepIn`, or `stepOut`;
5. evaluate integer expressions and inspect structures, arrays, pointers, and
   linear memory.

See [docs/VSCODE_DAP.md](docs/VSCODE_DAP.md) for installation instructions,
the supported DAP requests, and the complete smoke-test procedure.

## Command-line debugging

`tools/wasmine_dbg.py` provides a small GDB/LLDB-like command line frontend
that uses the existing DAP server as its backend. It requires only the Python
standard library and keeps the DAP transport separate from the command REPL.

```sh
python tools/wasmine_dbg.py build-dap2/wasmine \
    build/fixtures/debug_struct.wasm \
    --entry struct_answer \
    --source-root tests/fixtures
```

The available commands include `b file:line`, `run`, `continue`, `next`,
`step`, `finish`, `bt`, `info locals`, `p expression`, and `x/Nxb address`.
The frontend also accepts commands from standard input, which makes it suitable
for shell scripts and regression tests:

```sh
printf 'b debug_struct.c:9\nr\nc\nbt\ninfo locals\np point.x\nx/8xb 0xfff8\nq\n' |
    python tools/wasmine_dbg.py build-dap2/wasmine \
        build/fixtures/debug_struct.wasm --entry struct_answer \
        --source-root tests/fixtures
```

## RSP debugging

The optional RSP server can be used with GDB or LLDB:

```text
wasmine --rsp 23483 path/to/module.wasm --entry main
```

The RSP implementation exposes Wasm-native execution state rather than
pretending that the interpreter is executing native CPU instructions. The
supported protocol includes connection and target discovery, continue and
single-step execution, software breakpoints, virtual registers, memory access,
and target feature descriptions.

## Embedding

Applications can use the public header [`include/wasmine.h`](include/wasmine.h)
to create a VM, load a module from memory or a file, instantiate it, register
host callbacks, prepare an exported function call, and run or step the VM.
This makes `wasmine` suitable as a small Wasm execution component inside a
JavaScript engine, a debugger host, a test runner, or an embedded application.

## Current scope

`wasmine` currently focuses on the WebAssembly MVP-oriented instruction set
needed for debug fixtures and small programs. It intentionally does not aim to
provide AOT/JIT compilation or complete support for every WebAssembly
proposal. DWARF support covers the debug sections and location forms needed by
the current source-level debugging workflow; optimized code may still describe
locals that cannot be materialized at a particular stop point.

## License

See [LICENSE](LICENSE).
