#!/usr/bin/env python3
"""A small GDB/LLDB-like command-line frontend for wasmine's DAP server."""

import argparse
import base64
import json
import os
import re
import subprocess
import sys
from typing import Any, Dict, Iterable, List, Optional, Set, Tuple


class DAPTransport:
    """Owns the child process and the DAP Content-Length transport."""

    def __init__(self, executable: str):
        self.process = subprocess.Popen(
            [executable, "--dap"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=None,
        )
        self.sequence = 0
        self.events: List[Dict[str, Any]] = []

    def close(self) -> None:
        if self.process.poll() is None:
            try:
                self.process.kill()
            except OSError:
                pass
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()

    def _send(self, message: Dict[str, Any]) -> None:
        if self.process.stdin is None:
            raise RuntimeError("DAP stdin is unavailable")
        payload = json.dumps(message, separators=(",", ":")).encode("utf-8")
        self.process.stdin.write(
            b"Content-Length: " + str(len(payload)).encode("ascii") +
            b"\r\n\r\n" + payload
        )
        self.process.stdin.flush()

    def _receive(self) -> Dict[str, Any]:
        if self.process.stdout is None:
            raise RuntimeError("DAP stdout is unavailable")
        headers: Dict[str, str] = {}
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise RuntimeError("wasmine --dap closed the connection")
            if line in (b"\r\n", b"\n"):
                break
            text = line.decode("ascii").rstrip("\r\n")
            if ":" not in text:
                raise RuntimeError("invalid DAP header: " + repr(text))
            key, value = text.split(":", 1)
            headers[key.lower()] = value.strip()
        try:
            length = int(headers["content-length"])
        except (KeyError, ValueError) as error:
            raise RuntimeError("DAP response has no valid Content-Length") from error
        payload = self.process.stdout.read(length)
        if len(payload) != length:
            raise RuntimeError("DAP response ended before Content-Length")
        return json.loads(payload.decode("utf-8"))

    def request(self, command: str, arguments: Optional[Dict[str, Any]] = None,
                on_event=None) -> Dict[str, Any]:
        self.sequence += 1
        sequence = self.sequence
        message: Dict[str, Any] = {
            "seq": sequence,
            "type": "request",
            "command": command,
        }
        if arguments is not None:
            message["arguments"] = arguments
        self._send(message)
        while True:
            message = self._receive()
            if message.get("type") == "event":
                self.events.append(message)
                if on_event is not None:
                    on_event(message)
                continue
            if (message.get("type") == "response" and
                    message.get("request_seq") == sequence):
                return message

    def take_event(self, name: str) -> Optional[Dict[str, Any]]:
        for index, event in enumerate(self.events):
            if event.get("event") == name:
                return self.events.pop(index)
        return None

    def wait_for_event(self, names: Iterable[str]) -> Dict[str, Any]:
        wanted = set(names)
        while True:
            for index, event in enumerate(self.events):
                if event.get("event") in wanted:
                    return self.events.pop(index)
            event = self._receive()
            if event.get("type") != "event":
                continue
            self.events.append(event)


class WasmineDebugger:
    def __init__(self, executable: str, module: str, entry: str,
                 source_root: Optional[str]):
        self.transport = DAPTransport(executable)
        self.module = os.path.abspath(module)
        self.entry = entry
        self.source_root = (os.path.abspath(source_root)
                            if source_root else None)
        self.breakpoints: Dict[str, Set[int]] = {}
        self.launched = False
        self.stopped = False
        self.terminated = False

    def close(self) -> None:
        if self.launched and not self.terminated:
            try:
                self.transport.request("disconnect", {"terminateDebuggee": True})
            except (OSError, RuntimeError):
                pass
        self.transport.close()

    def _on_event(self, event: Dict[str, Any]) -> None:
        name = event.get("event")
        if name == "stopped":
            self.stopped = True
            self.terminated = False
        elif name == "terminated":
            self.terminated = True
            self.stopped = False

    def _request(self, command: str,
                 arguments: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        response = self.transport.request(command, arguments, self._on_event)
        if not response.get("success", False):
            message = response.get("message", "request failed")
            raise RuntimeError(f"{command}: {message}")
        return response

    def initialize(self) -> None:
        self._request("initialize", {"clientID": "wasmine-dbg"})
        self.transport.take_event("initialized")

    def _send_all_breakpoints(self) -> None:
        for source_path, lines in self.breakpoints.items():
            self._request("setBreakpoints", {
                "source": {"path": source_path},
                "breakpoints": [{"line": line} for line in sorted(lines)],
            })

    def add_breakpoint(self, specification: str) -> None:
        source, separator, line_text = specification.rpartition(":")
        if not separator or not source or not line_text.isdigit():
            raise ValueError("breakpoint must have the form file:line")
        line = int(line_text)
        if line <= 0:
            raise ValueError("breakpoint line must be positive")
        self.breakpoints.setdefault(source, set()).add(line)
        if self.launched:
            self._send_all_breakpoints()
        print(f"Breakpoint set at {source}:{line}")

    def run(self) -> None:
        if self.launched:
            self.continue_execution()
            return
        arguments: Dict[str, Any] = {
            "program": self.module,
            "entry": self.entry,
        }
        if self.source_root:
            arguments["sourceRoot"] = self.source_root
        self._request("launch", arguments)
        self.launched = True
        self._send_all_breakpoints()
        self._request("configurationDone")
        event = self.transport.wait_for_event({"stopped", "terminated"})
        self._on_event(event)
        self.print_stop(event)

    def _resume(self, command: str) -> None:
        if not self.launched:
            raise RuntimeError("the program is not running; use run first")
        self._request(command, {"threadId": 1})
        event = self.transport.wait_for_event({"stopped", "terminated"})
        self._on_event(event)
        self.print_stop(event)
        if command in ("next", "stepIn", "stepOut") and event.get("event") == "stopped":
            self.print_current_frame()

    def continue_execution(self) -> None:
        self._resume("continue")

    def step(self, command: str) -> None:
        self._resume(command)

    def print_stop(self, event: Dict[str, Any]) -> None:
        if event.get("event") == "terminated":
            print("Program terminated.")
            return
        body = event.get("body", {})
        print(f"Stopped: {body.get('reason', 'unknown')}")

    def stack_frames(self) -> List[Dict[str, Any]]:
        response = self._request("stackTrace", {
            "threadId": 1, "startFrame": 0, "levels": 64,
        })
        return response.get("body", {}).get("stackFrames", [])

    @staticmethod
    def _frame_location(frame: Dict[str, Any]) -> str:
        source = frame.get("source", {})
        path = source.get("path", "<unknown>")
        return f"{path}:{frame.get('line', 0)}"

    def print_current_frame(self) -> None:
        frames = self.stack_frames()
        if frames:
            frame = frames[0]
            print(f"{frame.get('name', '<unknown>')} at {self._frame_location(frame)}")

    def backtrace(self) -> None:
        for index, frame in enumerate(self.stack_frames()):
            print(f"#{index} {frame.get('name', '<unknown>')} "
                  f"at {self._frame_location(frame)} "
                  f"(frame {frame.get('id', 0)})")

    def _variables(self, reference: int) -> List[Dict[str, Any]]:
        return self._request("variables", {
            "variablesReference": reference,
        }).get("body", {}).get("variables", [])

    def _print_variables(self, variables: List[Dict[str, Any]], depth: int,
                         max_depth: int, visited: Set[int]) -> None:
        for variable in variables:
            name = variable.get("name", "")
            value = variable.get("value", "")
            type_name = variable.get("type", "")
            suffix = f" ({type_name})" if type_name else ""
            memory_reference = variable.get("memoryReference", "")
            location = (f" [memory={memory_reference}]"
                        if memory_reference else "")
            print(f"{'  ' * depth}{name} = {value}{suffix}{location}")
            reference = variable.get("variablesReference", 0)
            if (reference >= 200000 and depth < max_depth and
                    reference not in visited):
                visited.add(reference)
                self._print_variables(self._variables(reference), depth + 1,
                                      max_depth, visited)

    def info_locals(self, max_depth: int = 2) -> None:
        scopes = self._request("scopes", {"frameId": 1}) \
            .get("body", {}).get("scopes", [])
        for scope in scopes:
            if scope.get("name") == "Locals":
                reference = scope.get("variablesReference", 0)
                self._print_variables(self._variables(reference), 0,
                                      max_depth, set())
                return
        print("No locals available.")

    def evaluate(self, expression: str) -> None:
        response = self._request("evaluate", {
            "expression": expression,
            "frameId": 1,
        })
        body = response.get("body", {})
        print(f"{expression} = {body.get('result', '<unavailable>')}")

    def read_memory(self, count: int, address: str) -> None:
        response = self._request("readMemory", {
            "memoryReference": address,
            "count": count,
        })
        body = response.get("body", {})
        data = base64.b64decode(body.get("data", ""))
        start = int(body.get("address", address), 0)
        for offset in range(0, len(data), 16):
            chunk = data[offset:offset + 16]
            hex_bytes = " ".join(f"{byte:02x}" for byte in chunk)
            print(f"0x{start + offset:08x}: {hex_bytes}")
        unreadable = body.get("unreadableBytes", 0)
        if unreadable:
            print(f"unreadable bytes: {unreadable}")


HELP = """Commands:
  b FILE:LINE, break FILE:LINE  Set a source breakpoint
  r, run                         Launch and stop at the entry point
  c, continue                    Continue execution
  n, next                        Step over by source line
  s, step                        Step into by source line
  finish                         Step out of the current frame
  bt, backtrace                  Print the Wasm call stack
  info locals, fr v              Print locals and expand aggregates
  p EXPR, print EXPR             Evaluate an expression
  x/Nxb ADDRESS                  Read N bytes and print a hex dump
  h, help                        Show this help
  q, quit                        Disconnect and exit
"""


def execute_command(debugger: WasmineDebugger, line: str) -> bool:
    command = line.strip()
    if not command:
        return True
    if command in ("h", "help"):
        print(HELP, end="")
    elif command.startswith("break ") or command.startswith("b "):
        debugger.add_breakpoint(command.split(None, 1)[1])
    elif command in ("r", "run"):
        debugger.run()
    elif command in ("c", "continue"):
        debugger.continue_execution()
    elif command in ("n", "next"):
        debugger.step("next")
    elif command in ("s", "step"):
        debugger.step("stepIn")
    elif command == "finish":
        debugger.step("stepOut")
    elif command in ("bt", "backtrace"):
        debugger.backtrace()
    elif command in ("info locals", "fr v"):
        debugger.info_locals()
    elif command.startswith("print ") or command.startswith("p "):
        debugger.evaluate(command.split(None, 1)[1])
    elif command.startswith("x/"):
        match = re.fullmatch(r"x/(\d+)xb\s+(.+)", command)
        if not match:
            raise ValueError("memory command must have the form x/Nxb ADDRESS")
        debugger.read_memory(int(match.group(1)), match.group(2))
    elif command in ("q", "quit"):
        return False
    else:
        raise ValueError("unknown command; use help")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description="A GDB-like CLI for wasmine DAP")
    parser.add_argument("executable", help="path to the wasmine executable")
    parser.add_argument("module", help="path to the Wasm module")
    parser.add_argument("--entry", default="_start", help="exported entry function")
    parser.add_argument("--source-root", help="root for relative DWARF source paths")
    args = parser.parse_args()

    debugger = WasmineDebugger(args.executable, args.module, args.entry,
                                args.source_root)
    interactive = sys.stdin.isatty()
    try:
        debugger.initialize()
        print("wasmine DAP session ready.")
        while True:
            if interactive:
                print("(wasmine) ", end="", flush=True)
            line = sys.stdin.readline()
            if not line:
                break
            try:
                if not execute_command(debugger, line):
                    break
            except (RuntimeError, ValueError) as error:
                print(f"error: {error}")
    except (OSError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    finally:
        debugger.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
