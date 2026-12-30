import json
import subprocess
import sys


def send(process, sequence, command, arguments=None):
    body = {"seq": sequence, "type": "request", "command": command}
    if arguments is not None:
        body["arguments"] = arguments
    payload = json.dumps(body, separators=(",", ":")).encode("utf-8")
    process.stdin.write(b"Content-Length: " + str(len(payload)).encode("ascii") +
                        b"\r\n\r\n" + payload)
    process.stdin.flush()


def receive(process):
    headers = {}
    while True:
        line = process.stdout.readline()
        assert line, "DAP server closed while reading headers"
        if line in (b"\r\n", b"\n"):
            break
        text = line.decode("ascii").rstrip("\r\n")
        assert ":" in text, "invalid DAP header: %r" % text
        key, value = text.split(":", 1)
        headers[key.lower()] = value.strip()
    length = int(headers["content-length"])
    return json.loads(process.stdout.read(length).decode("utf-8"))


def main(executable, wasm_path):
    executable = executable.replace("\\", "/")
    wasm_path = wasm_path.replace("\\", "/")
    process = subprocess.Popen(
        [executable, "--dap"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        send(process, 1, "initialize", {"clientID": "wasmine-test"})
        initialize = receive(process)
        initialized = receive(process)
        assert initialize["success"]
        assert initialized["event"] == "initialized"

        send(process, 2, "launch", {"program": wasm_path, "entry": "debug_answer"})
        assert receive(process)["success"]

        send(process, 3, "setBreakpoints", {
            "source": {"path": "debug_min.c"},
            "breakpoints": [{"line": 4}],
        })
        breakpoints = receive(process)
        assert breakpoints["success"]
        assert breakpoints["body"]["breakpoints"] == [{"verified": True,
                                                         "line": 4}]

        send(process, 4, "configurationDone")
        configuration = receive(process)
        stopped = receive(process)
        assert configuration["success"]
        assert stopped["event"] == "stopped"
        assert stopped["body"]["reason"] == "entry"

        send(process, 5, "next", {"threadId": 1})
        next_response = receive(process)
        next_stop = receive(process)
        assert next_response["success"]
        assert next_stop["event"] == "stopped"
        assert next_stop["body"]["reason"] == "step"

        send(process, 6, "continue", {"threadId": 1})
        continued = receive(process)
        breakpoint_stop = receive(process)
        assert continued["success"]
        assert breakpoint_stop["event"] == "stopped"
        assert breakpoint_stop["body"]["reason"] == "breakpoint"

        send(process, 7, "stepIn", {"threadId": 1})
        stepped = receive(process)
        step_stop = receive(process)
        assert stepped["success"]
        assert step_stop["event"] in ("stopped", "terminated")
        if step_stop["event"] == "stopped":
            assert step_stop["body"]["reason"] == "step"

        send(process, 8, "threads")
        threads = receive(process)
        assert threads["success"]
        assert threads["body"]["threads"] == [{"id": 1, "name": "main"}]

        send(process, 9, "stackTrace", {"threadId": 1})
        stack = receive(process)
        assert stack["success"]
        frame = stack["body"]["stackFrames"][0]
        assert frame["id"] == 1
        assert frame["name"] == "debug_answer"
        assert frame["instructionPointerReference"].startswith("0x")
        assert frame["source"]["path"] == "debug_min.c"
        assert frame["line"] == 4

        send(process, 10, "scopes", {"frameId": 1})
        scopes = receive(process)
        assert scopes["success"]
        assert scopes["body"]["scopes"][0]["name"] == "Locals"
        variables_reference = scopes["body"]["scopes"][0]["variablesReference"]

        send(process, 11, "variables", {
            "variablesReference": variables_reference,
        })
        variables = receive(process)
        assert variables["success"]
        assert variables["body"]["variables"][0]["name"] == "value"
        assert variables["body"]["variables"][0]["type"] == "int"
        assert variables["body"]["variables"][0]["memoryReference"] == "fbreg+12"

        send(process, 12, "evaluate", {
            "expression": "local0",
            "frameId": 1,
        })
        evaluated = receive(process)
        assert evaluated["success"]
        local0 = int(evaluated["body"]["result"])

        send(process, 13, "evaluate", {
            "expression": "local0 + 1",
            "frameId": 1,
        })
        arithmetic = receive(process)
        assert arithmetic["success"]
        assert arithmetic["body"]["result"] == str(local0 + 1)

        send(process, 14, "evaluate", {
            "expression": "local0 + 1 * 2",
            "frameId": 1,
        })
        precedence = receive(process)
        assert precedence["success"]
        assert precedence["body"]["result"] == str(local0 + 2)

        send(process, 15, "readMemory", {
            "memoryReference": "0x0",
            "count": 4,
        })
        memory = receive(process)
        assert memory["success"]
        assert len(memory["body"]["data"]) == 8

        send(process, 16, "disconnect")
        assert receive(process)["success"]
        assert receive(process)["event"] == "terminated"
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
