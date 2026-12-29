# wasmine — v0.1 Design Specification

## 1. Product overview

`wasmine` is a small, embeddable launcher and interpreter for WebAssembly
modules containing DWARF debug information. It is intended to run such modules
under GDB or LLDB through the GDB Remote Serial Protocol (RSP), while keeping
the build and runtime dependency footprint small.

The name combines `wasm` and `mine` (“my Wasm”). Both `wasmine` and `WasmMine`
are acceptable visual forms; the project and source identifier is `wasmine`.

## 2. Design goals and scope

### Goals

- Prioritize source-level debugging using DWARF.
- Keep the implementation in portable C99 or C11 without GNU extensions.
- Avoid dependencies on large compiler or runtime libraries such as LLVM and
  Cranelift.
- Provide the same VM core for a standalone CLI and an embedding C API.
- Keep VM and instance state in explicit structures so multiple instances can
  coexist safely.
- Make execution interruptible at instruction boundaries.

### Non-goals for v0.1

- AOT or JIT compilation.
- Native code generation or instruction reordering.
- Complex DWARF rewriting.
- Full support for every current WebAssembly proposal.

## 3. Execution engine

`wasmine` is a pure interpreter. A VM instance owns all execution state and
must not depend on mutable process-global VM state.

The execution loop shall support:

- one-instruction stepping;
- stopping at software breakpoints;
- returning control when an external interrupt is requested;
- returning traps and host-callback errors to the caller;
- resuming the same instance after a stop.

The initial implementation targets the WebAssembly MVP plus the features
needed for debugging and hosting:

- structured control flow and traps;
- `i32`, `i64`, `f32`, and `f64` values and numeric instructions;
- locals and globals;
- loads, stores, and linear memory;
- `call` and `call_indirect`;
- `memory.size` and `memory.grow`;
- imports and exports;
- a minimal C callback mechanism for imported host functions.

Unsupported proposals must be rejected during decoding with a structured
diagnostic rather than silently misinterpreted.

## 4. Program counter and module offsets

The interpreter's canonical PC is not a native address and is not a raw file
offset. It identifies an instruction within a function body:

```c
typedef struct {
    uint32_t function_index;
    uint32_t body_offset;
} wasmine_pc;
```

`body_offset` is the byte offset of the instruction within that function's
decoded code body. The implementation shall also retain, for every defined
function:

- the offset of its body relative to the start of the Wasm `code` section;
- the offset of its body relative to the start of the module file;
- the body size and instruction boundaries.

These offsets allow DWARF address conventions to be mapped without modifying
the original debug sections. Lookup may use a direct array or binary search,
depending on the query.

The distinction between these coordinate spaces must remain explicit:

1. `wasmine_pc`: interpreter identity of an instruction;
2. code-section offset: Wasm code layout coordinate;
3. module-file offset: location in the original `.wasm` byte stream;
4. DWARF address: debugger-facing address interpreted according to the module
   debug-address convention.

For v0.1, the default DWARF address convention is a code-space address derived
from the function body and instruction offset. The mapping must be exposed to
the debugger layer rather than assumed implicitly by the interpreter.

## 5. Wasm module and DWARF handling

The decoder shall preserve all custom sections, including but not limited to:

- `.debug_info`;
- `.debug_abbrev`;
- `.debug_line`;
- `.debug_str`;
- `.debug_ranges` and related sections.

Each preserved section retains its original bytes, name, payload size, and
module-file offset. The interpreter may parse selected DWARF data later, but
must not require rewriting or discarding the original sections.

The decoder shall report malformed sections, invalid lengths, unsupported
features, and out-of-range indices as explicit errors.

## 6. Debugger integration

The optional `debug_rsp` layer provides the minimum RSP transport and control
needed by GDB and LLDB:

- connection and capability discovery;
- stop reason query;
- continue and single-step;
- software breakpoint insertion and removal;
- virtual register read and write;
- linear-memory read and write;
- target feature description;
- executable/module transfer where required by the debugger.

The initial packet set is:

- `qSupported`;
- `?`;
- `g` and `G`;
- `m` and `M`;
- `c` and `s`;
- `Z0` and `z0`;
- `qXfer:features:read`;
- `qXfer:exec-file:read` where required;
- `vCont` when needed by the selected debugger.

Wasm does not expose native CPU registers. RSP registers therefore represent a
documented virtual target containing at least the current function, current
instruction offset, call-frame information, and debugger-visible execution
state. Operand stack and locals are exposed through debugger extensions or
structured VM inspection APIs, rather than pretending they are native
registers.

Source-level variables, stack frames, module metadata, and richer Wasm state
may be added through LLDB-oriented extension packets after the minimum RSP
path works.

RSP compatibility alone does not guarantee complete source-level debugging;
LLDB/GDB target descriptions and DWARF address interpretation must be tested
with real toolchains.

## 7. Architecture

The implementation is divided into four layers:

1. `cli` / host API — command-line startup and the public C API;
2. `wasm_core` — decoding, module representation, VM state, and interpretation;
3. `debug_rsp` — optional RSP transport and debugger control;
4. `pal` — operating-system abstraction for sockets, interrupts, clocks, and
   allocation.

The core must not depend on the CLI or RSP layers. The RSP layer controls a VM
through an explicit host-facing interface.

## 8. State and interruption model

All mutable VM state belongs to an instance structure. This includes modules,
call stacks, operand stacks, memories, tables, breakpoints, stop state, and
host callback registrations.

Operating-system signal or console interruption may use a small process-level
dispatcher in `pal`, but it must request interruption of an explicitly
registered instance and must not contain VM execution state.

Execution callbacks shall be able to observe at least:

- instruction boundaries;
- breakpoint hits;
- traps;
- external interrupt requests;
- host callback failures.

## 9. Hosting and C API direction

The public API will be provided by an independent header, `wasmine.h`. It will
use opaque handles where practical and make ownership explicit.

The initial hosting API shall support:

- create/destroy a VM instance;
- load a Wasm module from memory or a file;
- register a host function callback for an imported function;
- find and invoke an exported function;
- run, stop, and single-step an instance;
- retrieve stop, trap, and diagnostic information.

Callbacks must receive an explicit VM/context pointer and value arrays. They
must not rely on global mutable state. Timeout and interruption control must be
possible from the embedding host without requiring the host to modify the
interpreter loop.

## 10. Platform and build requirements

- Language: portable C99 or C11.
- No GNU C extensions in the core.
- Primary platforms: POSIX systems such as Linux and macOS.
- Windows: MSVC and MinGW-compatible coding style.
- Build systems: `CMakeLists.txt` and a small POSIX `Makefile`.
- Runtime dependencies: standard C library and platform APIs through `pal`.

Platform-specific implementations are named `pal_posix.c` and `pal_win32.c`
where applicable.

## 11. Milestones

### Phase 1 — minimal interpreter

- Decode a Wasm module and validate supported sections.
- Preserve custom/DWARF sections with their offsets.
- Implement the MVP-oriented instruction subset above.
- Implement function-body offset tables and `wasmine_pc`.
- Add imports, exports, `call_indirect`, and minimal C host callbacks.
- Provide deterministic traps and one-instruction stepping.

### Phase 2 — remote debugging foundation

- Implement `pal` sockets and interrupt handling.
- Implement the minimum RSP packet set.
- Support one-instruction stepping, breakpoints, and memory inspection over TCP.
- Provide a documented virtual register target description.

### Phase 3 — DWARF integration validation

- Test modules produced by Clang, for example with `clang --target=wasm32 -g`.
- Validate line stepping, call stacks, source locations, and variables.
- Adjust the DWARF address mapping and debugger extensions as required.

### Phase 4 — public API and JavaScript hosting

- Stabilize and document `wasmine.h`.
- Add file and memory loading APIs and clear ownership rules.
- Integrate with JavaScript engines through the public C API.
- Validate host-controlled interruption and timeout behavior.

## 12. v0.1 acceptance criteria

The v0.1 prototype is considered complete when it can:

1. load a supported DWARF-bearing `.wasm` without discarding its custom
   sections;
2. execute a representative MVP program interpretively;
3. stop and resume at a deterministic instruction boundary;
4. register and invoke a C host callback;
5. expose a Wasm module through RSP to a debugger;
6. set a breakpoint, single-step, and read linear memory;
7. report the current location using the documented PC and DWARF mapping;
8. build on at least one POSIX platform and one Windows toolchain.

## 13. Implemented v0.1 debug surface

The current prototype includes a stdio Debug Adapter Protocol (DAP) layer in
addition to the optional RSP layer. The DAP server is enabled with
`WASMINE_ENABLE_DAP=ON` and is intentionally disabled for
`WASMINE_NO_STDIO=ON` builds.

The implemented DAP request set is:

- `initialize`, `launch`, and `configurationDone`;
- `threads`, `stackTrace`, `scopes`, and `variables`;
- `setBreakpoints`, `continue`, `next`, `stepIn`, and `stepOut`;
- `evaluate`, `readMemory`, `disconnect`, and `terminate`.

The adapter emits the standard `initialized` event after `initialize` and
emits `stopped`, `continued`, and `terminated` events as execution changes
state.

`sourceRoot` may be supplied by the launch request. Relative DWARF source
paths are resolved below that directory before being returned to the client.
The DAP layer uses the following reference ranges:

- `1001` and above for frame-local scopes (`frameId + 1000`);
- `200000` and above for lazily expanded structures, arrays, and pointees.

Expansion references are discarded whenever execution stops, so they never
retain stale VM addresses across a resume. `memoryReference` values use
`0x...` for concrete linear-memory addresses and retain `fbreg` or `wasm`
location text when a source variable has not been materialized in memory.

The current expression evaluator supports integer literals, local names,
`+`, `-`, `*`, `/`, member access with `.`, pointer member access with `->`,
and non-negative array or pointer indexing with `[index]`. Structure and
array expansion is bounded by the DAP response buffer and by linear-memory
range checks.

DWARF support currently covers `.debug_line`, selected DWARF v4
`.debug_info` DIEs, `.debug_abbrev`, and `.debug_str`. The type graph includes
base, pointer, structure, member, array, and subrange nodes. `DW_AT_location`
supports `DW_OP_fbreg` and `DW_OP_WASM_location`; `DW_AT_frame_base` supports
the same location forms and falls back to the Wasm stack-pointer global when
no explicit frame base is available. The Wasm `name` custom section remains a
fallback for function and local names.

Known limitations are deliberate for this prototype:

- optimized code may describe a DWARF local that has no live Wasm execution
  slot; such a local is reported as unavailable unless its `fbreg` location
  can be resolved;
- the DAP implementation uses fixed response buffers, including an 8 KiB
  expansion response buffer, so very large aggregates are truncated or
  omitted;
- pointer expansion is one level at a time and refuses invalid or out-of-range
  pointee addresses;
- the expression evaluator is not a general C parser and does not evaluate
  casts, function calls, or arbitrary DWARF location expressions.

## 14. Build configurations

The supported CMake configurations are:

```text
cmake -S . -B build -DWASMINE_ENABLE_RSP=ON
cmake --build build

cmake -S . -B build-dap2 -DWASMINE_ENABLE_DAP=ON
cmake --build build-dap2

cmake -S . -B build-no-stdio -DWASMINE_NO_STDIO=ON
cmake --build build-no-stdio
```

The first configuration provides the core and RSP layers, the second adds the
stdio DAP server, and the third verifies that the core can be built without
stdio-backed file loading. The core remains C11 with extensions disabled and
has no dependency on LLVM, Cranelift, or another compiler runtime.

