# LLDB WebAssembly Integration Notes

This document records the LLDB integration findings reproduced with `wasmine`
and a DWARF-enabled `debug_min.wasm` fixture. The notes are intended for an
LLVM/LLDB issue or patch review.

## Test environment

- Windows host with the LLDB `wasm` process plugin.
- A target created from a DWARF-enabled `debug_min.wasm`.
- `wasmine` RSP support for `qXfer:features:read`, `qXfer:exec-file:read`,
  `qXfer:libraries:read`, 64-bit `pc`, `qWasmCallStack`, `c`, `s`, `Z0`, and
  `z0`.
- The Wasm object reports a code load base of `0x4000000000000000`.

`frame.GetRegisters()` currently returns no register sets and only
`frame.FindRegister("pc")` is valid. This is a separate register-context
exposure issue: the RSP `p0` response is valid.

## Issue 1: synchronous `process connect` waits after an initial stop

### Symptom

`process connect --plugin wasm connect://localhost:<port>` completes the RSP
handshake, `qWasmCallStack:1`, `jThreadExtendedInfo:`, and `qC -> QC1`, but
does not return to the prompt. Disconnecting the server releases the command.

### Cause

The synchronous command path calls `Platform::DoConnectProcess()`, which calls
`WaitForProcessToStop(..., wait_always=true)`. `ProcessGDBRemote::DoConnectRemote`
has already received the initial stop reply and set the process to
`eStateStopped`, so the synchronous path waits for another stop event.

### Evidence

`SBTarget.ConnectRemote()` receives `eStateStopped` immediately and produces a
stop event without using the command-layer synchronous wait.

### Proposed fix

Skip the wait when the connection has already reached a valid stopped state, or
change the connection path so the initial stopped event is consumed by the
synchronous listener.

## Issue 2: Wasm dynamic loading does not load the `code` section

### Symptom

`qXfer:libraries:read` returns a module with base address
`0x4000000000000000`, and the target contains one module, but
`ResolveLoadAddress(0x4000000000000004)` has no module or section and no DWARF
line entry.

### Cause

The Wasm module's `code` section starts at file address zero and remains
unloaded. Applying `SetModuleLoadAddress()` does not update the section load
address used by target address resolution. Applying the load address before
connecting is also overwritten by the connection setup.

### Evidence

After connecting, this direct operation resolves the function and source line:

```cpp
target.SetSectionLoadAddress(code_section, 0x4000000000000000);
```

The result is `debug_answer` at `debug_min.c:2`.

### Proposed fix

When `DynamicLoaderWasmDYLD` processes the library list, apply the reported base
address to the module's `code` section with `SetSectionLoadAddress()` after the
remote module has been loaded.

## Issue 3: Wasm instruction stepping requires an unsupported thread breakpoint

### Symptom

`process.Continue()` sends `$c` and returns to a stopped state. In contrast,
`SBThread.StepInstruction(False)` creates a step plan but times out without
sending `$s` or `$vCont;s`.

### Cause

The step resume path calls `SetThreadCreationBreakpoint()`, which returns
`nullptr` for the Wasm target. LLDB logs:

```text
Failed to create new thread notification breakpoint.
```

The resume preparation then does not reach the RSP resume packet.

### Proposed fix

Wasm should not require a native thread-creation breakpoint for instruction
stepping. Either skip this operation for Wasm or treat a missing breakpoint as
non-fatal in the step resume path.

## Suggested upstream regression coverage

The three issues should be tested independently:

1. Synchronous `process connect` returns after an initial stopped event.
2. A Wasm library-list base address populates the `code` section load address.
3. Wasm instruction stepping sends `s` or `vCont;s` and returns a stop event.

The `wasmine` repository contains a temporary SB API regression test for the
connection, section loading, DWARF line resolution, and `Continue()` path in
`tests/test_lldb_sb.py`.
