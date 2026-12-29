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
    length = 0
    for line in headers.decode().splitlines():
        if line.lower().startswith("content-length:"):
            length = int(line.split(":", 1)[1].strip())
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
        request(process, 1, "initialize", {"clientID": "wasmine-array-test"})
        request(process, 2, "launch", {"program": wasm, "entry": "array_answer"})
        request(process, 3, "setBreakpoints", {
            "source": {"path": "debug_array.c"},
            "breakpoints": [{"line": 4}],
        })
        request(process, 4, "configurationDone")
        request(process, 5, "threads")
        stopped = request(process, 6, "continue")
        assert stopped["success"]
        scopes = request(process, 7, "scopes", {"frameId": 1})
        reference = scopes["body"]["scopes"][0]["variablesReference"]
        variables = request(process, 8, "variables", {
            "variablesReference": reference
        })["body"]["variables"]
        values = next(item for item in variables if item["name"] == "values")
        assert values["variablesReference"] >= 200000
        elements = request(process, 9, "variables", {
            "variablesReference": values["variablesReference"]
        })["body"]["variables"]
        assert [item["value"] for item in elements] == ["10", "20", "30"]
        request(process, 10, "disconnect", {"terminateDebuggee": True})
    finally:
        process.kill()
        process.wait()


if __name__ == "__main__":
    main()
