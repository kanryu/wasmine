import subprocess
import sys
from test_dap import receive, send


def main(executable, wasm_path):
    p = subprocess.Popen([executable.replace("\\", "/"), "--dap"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE)
    try:
        send(p, 1, "initialize", {"clientID": "struct-values"})
        assert receive(p)["success"]
        assert receive(p)["event"] == "initialized"
        send(p, 2, "launch", {"program": wasm_path.replace("\\", "/"),
                               "entry": "struct_answer"})
        assert receive(p)["success"]
        send(p, 3, "setBreakpoints", {
            "source": {"path": "debug_struct.c"},
            "breakpoints": [{"line": 9}],
        })
        assert receive(p)["success"]
        send(p, 4, "configurationDone")
        assert receive(p)["success"]
        assert receive(p)["event"] == "stopped"
        send(p, 5, "continue", {"threadId": 1})
        assert receive(p)["success"]
        stop = receive(p)
        assert stop["event"] == "stopped"
        assert stop["body"]["reason"] == "breakpoint"
        send(p, 8, "scopes", {"frameId": 1})
        scope = receive(p)["body"]["scopes"][0]["variablesReference"]
        send(p, 9, "variables", {"variablesReference": scope})
        receive(p)
        send(p, 6, "evaluate", {"expression": "point.x", "frameId": 1})
        x = receive(p)
        send(p, 7, "evaluate", {"expression": "point.y", "frameId": 1})
        y = receive(p)
        assert x["success"] and y["success"]
        assert x["body"]["result"] == "3"
        assert y["body"]["result"] == "4"
    finally:
        if p.poll() is None:
            p.terminate(); p.wait(timeout=5)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
