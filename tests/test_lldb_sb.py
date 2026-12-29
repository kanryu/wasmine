"""Run the temporary LLDB SB API regression test inside LLDB's Python host.

Required environment variables:
  WASMINE_EXECUTABLE: path to the RSP-enabled wasmine executable.
  WASMINE_DEBUG_WASM: path to a DWARF-enabled Wasm fixture.
  WASMINE_RSP_PORT: an unused TCP port.

Example:
  lldb -b -o "script exec(open('tests/test_lldb_sb.py').read())" -o quit
"""

import os
import subprocess
import time

import lldb


CODE_LOAD_BASE = 0x4000000000000000
INITIAL_PC = CODE_LOAD_BASE + 4


def run_regression(wasm_path, executable, port):
    server = subprocess.Popen(
        [executable, "--rsp", str(port), wasm_path, "--entry", "debug_answer"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        time.sleep(0.5)
        target = lldb.debugger.CreateTarget(wasm_path)
        assert target.IsValid(), "failed to create Wasm target"

        listener = lldb.SBListener("wasmine-regression")
        error = lldb.SBError()
        process = target.ConnectRemote(
            listener, "connect://localhost:%d" % port, "wasm", error
        )
        assert error.Success() and process.IsValid(), "remote connect failed"

        event = lldb.SBEvent()
        stopped = False
        while listener.WaitForEvent(2, event):
            if lldb.SBProcess.GetStateFromEvent(event) == lldb.eStateStopped:
                stopped = True
                break
        assert stopped, "the initial stopped event was not received"

        module = target.GetModuleAtIndex(0)
        assert module.IsValid(), "connected Wasm module is missing"
        code = module.FindSection("code")
        if not code.IsValid():
            code = module.GetSectionAtIndex(0)
        load_error = target.SetSectionLoadAddress(code, CODE_LOAD_BASE)
        assert load_error.Success(), "failed to load the code section"

        thread = process.GetThreadAtIndex(0)
        assert thread.IsValid(), "connected thread is invalid"
        assert thread.GetNumFrames() >= 1, "no Wasm frame was created"
        before = thread.GetFrameAtIndex(0)
        before_line = before.GetLineEntry()
        assert before.GetPC() == INITIAL_PC
        assert before.GetFunctionName() == "debug_answer"
        assert before_line.IsValid()
        assert before_line.GetFileSpec().GetFilename() == "debug_min.c"
        assert before_line.GetLine() == 2

        continue_error = process.Continue()
        assert continue_error.Success(), "Continue failed"
        assert process.GetState() == lldb.eStateStopped
        after = thread.GetFrameAtIndex(0)
        assert after.GetPC() != before.GetPC(), "PC did not advance"
    finally:
        if server.poll() is None:
            server.terminate()
            server.wait(timeout=5)


def main():
    wasm_path = os.environ["WASMINE_DEBUG_WASM"]
    executable = os.environ["WASMINE_EXECUTABLE"]
    port = int(os.environ.get("WASMINE_RSP_PORT", "23560"))
    run_regression(wasm_path, executable, port)
    print("LLDB SB regression passed", flush=True)


main()
