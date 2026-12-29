import os
import socket
import subprocess
import sys
import tempfile
import time

from test_rsp import MODULE, enable_no_ack, exchange_no_ack


def main(executable):
    port = 23482
    with tempfile.NamedTemporaryFile(suffix=".wasm", delete=False) as module_file:
        module_file.write(MODULE)
        module_path = module_file.name
    process = subprocess.Popen(
        [executable, "--rsp", str(port), module_path, "--entry", "run"])
    try:
        deadline = time.time() + 5
        while time.time() < deadline:
            try:
                sock = socket.create_connection(("127.0.0.1", port), timeout=1)
                break
            except OSError:
                time.sleep(0.05)
        else:
            raise AssertionError("RSP server did not start")
        with sock:
            enable_no_ack(sock)
            assert exchange_no_ack(sock, "qSupported:swbreak+").startswith("PacketSize=")
            assert exchange_no_ack(sock, "QThreadSuffixSupported") == "OK"
            assert exchange_no_ack(sock, "QListThreadsInStopReply") == "OK"
            assert exchange_no_ack(sock, "qHostInfo") == \
                "triple:wasm32-unknown-unknown;endian:little;ptrsize:4;"
    finally:
        process.terminate()
        process.wait(timeout=5)
        os.unlink(module_path)


if __name__ == "__main__":
    main(sys.argv[1])
