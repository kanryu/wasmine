import subprocess
import sys

from test_dap import receive, send


def main(executable, wasm_path):
    executable = executable.replace("\\", "/")
    wasm_path = wasm_path.replace("\\", "/")
    process = subprocess.Popen([executable, "--dap"], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        send(process, 1, "initialize", {"clientID": "wasmine-pointer-test"})
        assert receive(process)["success"]
        assert receive(process)["event"] == "initialized"
        send(process, 2, "launch", {"program": wasm_path,
                                     "entry": "pointer_answer"})
        assert receive(process)["success"]
        send(process, 3, "configurationDone")
        assert receive(process)["success"]
        assert receive(process)["event"] == "stopped"
        send(process, 4, "scopes", {"frameId": 1})
        reference = receive(process)["body"]["scopes"][0]["variablesReference"]
        send(process, 5, "variables", {"variablesReference": reference})
        variables = receive(process)["body"]["variables"]
        pointers = [item for item in variables if item["name"] == "ptr"]
        assert len(pointers) == 1
        assert pointers[0]["type"] == "int *"
        assert pointers[0]["variablesReference"] == 0
        send(process, 6, "evaluate", {"expression": "ptr[0]", "frameId": 1})
        evaluated = receive(process)
        assert not evaluated["success"]
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
