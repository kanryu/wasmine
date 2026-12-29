import subprocess
import sys

from test_dap import receive, send


def main(executable, wasm_path):
    executable = executable.replace("\\", "/")
    wasm_path = wasm_path.replace("\\", "/")
    process = subprocess.Popen([executable, "--dap"], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        send(process, 1, "initialize", {"clientID": "wasmine-nested-test"})
        assert receive(process)["success"]
        assert receive(process)["event"] == "initialized"
        send(process, 2, "launch", {"program": wasm_path,
                                     "entry": "nested_answer"})
        assert receive(process)["success"]
        send(process, 3, "setBreakpoints", {
            "source": {"path": "debug_nested.c"},
            "breakpoints": [{"line": 14}],
        })
        assert receive(process)["success"]
        send(process, 4, "configurationDone")
        assert receive(process)["success"]
        assert receive(process)["event"] == "stopped"
        send(process, 5, "continue", {"threadId": 1})
        assert receive(process)["success"]
        assert receive(process)["body"]["reason"] == "breakpoint"
        send(process, 6, "evaluate", {"expression": "value.inner.x",
                                       "frameId": 1})
        evaluated = receive(process)
        assert evaluated["success"]
        assert evaluated["body"]["result"] == "1"
        send(process, 7, "evaluate", {"expression": "value.inner.y",
                                       "frameId": 1})
        evaluated_y = receive(process)
        assert evaluated_y["success"]
        assert evaluated_y["body"]["result"] == "2"
        send(process, 8, "scopes", {"frameId": 1})
        reference = receive(process)["body"]["scopes"][0]["variablesReference"]
        send(process, 9, "variables", {"variablesReference": reference})
        value = receive(process)["body"]["variables"][0]
        assert value["name"] == "value"
        assert value["type"] == "Outer"
        send(process, 10, "variables",
             {"variablesReference": value["variablesReference"]})
        members = receive(process)["body"]["variables"]
        assert [item["name"] for item in members] == ["inner", "z"]
        send(process, 11, "variables",
             {"variablesReference": members[0]["variablesReference"]})
        nested = receive(process)["body"]["variables"]
        assert [item["name"] for item in nested] == ["x", "y"]
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
