import base64
import json
import os
import subprocess
import sys
import tempfile


MEMORY_MODULE = bytes([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7f,
    0x03, 0x02, 0x01, 0x00,
    0x05, 0x03, 0x01, 0x00, 0x01,
    0x07, 0x07, 0x01, 0x03, ord('r'), ord('u'), ord('n'), 0x00, 0x00,
    0x0a, 0x10, 0x01, 0x0e, 0x00,
    0x41, 0x00, 0x41, 0x2a, 0x36, 0x02, 0x00,
    0x41, 0x00, 0x28, 0x02, 0x00, 0x0b,
])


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
        assert line
        if line in (b"\r\n", b"\n"):
            break
        key, value = line.decode("ascii").rstrip("\r\n").split(":", 1)
        headers[key.lower()] = value.strip()
    length = int(headers["content-length"])
    return json.loads(process.stdout.read(length).decode("utf-8"))


def main(executable):
    with tempfile.NamedTemporaryFile(suffix=".wasm", delete=False) as module:
        module.write(MEMORY_MODULE)
        module_path = module.name
    process = subprocess.Popen(
        [executable.replace("\\", "/"), "--dap"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        send(process, 1, "initialize")
        assert receive(process)["success"]
        assert receive(process)["event"] == "initialized"
        send(process, 2, "launch", {"program": module_path, "entry": "run"})
        assert receive(process)["success"]
        send(process, 3, "configurationDone")
        assert receive(process)["success"]
        assert receive(process)["event"] == "stopped"
        send(process, 4, "readMemory",
             {"memoryReference": "0x0", "count": 4})
        response = receive(process)
        assert response["success"]
        assert response["body"]["data"] == base64.b64encode(b"\0\0\0\0").decode()
        send(process, 5, "disconnect")
        assert receive(process)["success"]
        assert receive(process)["event"] == "terminated"
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)
        os.unlink(module_path)


if __name__ == "__main__":
    main(sys.argv[1])
