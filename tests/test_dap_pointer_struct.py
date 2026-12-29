import json
import subprocess
import sys


def send(process, sequence, command, arguments=None):
    message = {"seq": sequence, "type": "request", "command": command}
    if arguments is not None:
        message["arguments"] = arguments
    payload = json.dumps(message, separators=(",", ":")).encode()
    process.stdin.write(
        b"Content-Length: " + str(len(payload)).encode() + b"\r\n\r\n" + payload
    )
    process.stdin.flush()


def receive(process):
    headers = b""
    while not headers.endswith(b"\r\n\r\n"):
        byte = process.stdout.read(1)
        if not byte:
            raise RuntimeError("DAP server closed before a response")
        headers += byte
    length = next(
        int(line.split(":", 1)[1].strip())
        for line in headers.decode().splitlines()
        if line.lower().startswith("content-length:")
    )
    return json.loads(process.stdout.read(length))


def request(process, sequence, command, arguments=None):
    send(process, sequence, command, arguments)
    while True:
        message = receive(process)
        if message.get("type") == "response" and message.get("request_seq") == sequence:
            return message


def main():
    executable = sys.argv[1]
    wasm = sys.argv[2]
    process = subprocess.Popen(
        [executable, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
    )
    try:
        request(process, 1, "initialize", {"clientID": "wasmine-pointer-struct-test"})
        request(process, 2, "launch", {
            "program": wasm, "entry": "pointer_struct_answer"
        })
        request(process, 3, "setBreakpoints", {
            "source": {"path": "debug_pointer_struct.c"},
            "breakpoints": [{"line": 10}],
        })
        request(process, 4, "configurationDone")
        request(process, 5, "continue")
        scope = request(process, 6, "scopes", {"frameId": 1})
        reference = scope["body"]["scopes"][0]["variablesReference"]
        variables = request(process, 7, "variables", {
            "variablesReference": reference
        })["body"]["variables"]
        pointer = next(item for item in variables if item["name"] == "ptr")
        assert pointer["variablesReference"] >= 200000
        members = request(process, 8, "variables", {
            "variablesReference": pointer["variablesReference"]
        })["body"]["variables"]
        assert {item["name"]: item["value"] for item in members} == {
            "x": "3", "y": "4"
        }
        evaluated = request(process, 9, "evaluate", {
            "expression": "ptr->y", "frameId": 1
        })
        assert evaluated["success"] and evaluated["body"]["result"] == "4"
        request(process, 10, "disconnect", {"terminateDebuggee": True})
    finally:
        process.kill()
        process.wait()


if __name__ == "__main__":
    main()
