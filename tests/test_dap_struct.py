import subprocess
import sys

from test_dap import receive, send


def main(executable, wasm_path):
    executable = executable.replace("\\", "/")
    wasm_path = wasm_path.replace("\\", "/")
    process = subprocess.Popen([executable, "--dap"], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        send(process, 1, "initialize", {"clientID": "wasmine-struct-test"})
        assert receive(process)["success"]
        assert receive(process)["event"] == "initialized"
        send(process, 2, "launch", {"program": wasm_path,
                                     "entry": "struct_answer"})
        assert receive(process)["success"]
        send(process, 3, "configurationDone")
        assert receive(process)["success"]
        assert receive(process)["event"] == "stopped"
        send(process, 4, "scopes", {"frameId": 1})
        scopes = receive(process)
        reference = scopes["body"]["scopes"][0]["variablesReference"]
        send(process, 5, "variables", {"variablesReference": reference})
        variables = receive(process)["body"]["variables"]
        point = variables[0]
        assert point["name"] == "point"
        assert point["type"] == "Point"
        assert point["variablesReference"] >= 200000
        send(process, 6, "variables",
             {"variablesReference": point["variablesReference"]})
        members = receive(process)["body"]["variables"]
        assert [(item["name"], item["value"]) for item in members] == [
            ("x", "0"), ("y", "0")]
        assert members[0]["memoryReference"] == "0x10008"
        assert members[1]["memoryReference"] == "0x1000c"
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
