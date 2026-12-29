import os
import socket
import subprocess
import sys
import tempfile
import time


MODULE = bytes([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7f,
    0x03, 0x02, 0x01, 0x00,
    0x05, 0x03, 0x01, 0x00, 0x01,
    0x07, 0x07, 0x01, 0x03, ord('r'), ord('u'), ord('n'), 0x00, 0x00,
    0x0a, 0x10, 0x01, 0x0e, 0x00,
    0x41, 0x00, 0x41, 0x2a, 0x36, 0x02, 0x00,
    0x41, 0x00, 0x28, 0x02, 0x00, 0x0b,
])


def packet(payload, checksum=None):
    value = sum(payload.encode("ascii")) & 0xff if checksum is None else checksum
    return b"$" + payload.encode("ascii") + b"#" + f"{value:02x}".encode("ascii")


def request(sock, payload):
    sock.sendall(packet(payload))
    assert sock.recv(1) == b"+"
    data = bytearray()
    while sock.recv_into(memoryview(data), 0) == 0:
        pass


def read_response(sock):
    data = bytearray()
    while True:
        byte = sock.recv(1)
        assert byte
        if byte == b"$":
            break
    while True:
        byte = sock.recv(1)
        assert byte
        if byte == b"#":
            break
        data.extend(byte)
    checksum = int(sock.recv(2), 16)
    assert checksum == sum(data) & 0xff
    return data.decode("ascii")


def exchange(sock, payload):
    sock.sendall(packet(payload))
    assert sock.recv(1) == b"+"
    return read_response(sock)


def enable_no_ack(sock):
    sock.sendall(packet("QStartNoAckMode"))
    assert sock.recv(1) == b"+"
    assert read_response(sock) == "OK"


def exchange_no_ack(sock, payload):
    sock.sendall(packet(payload))
    return read_response(sock)


def main(executable):
    port = 23481
    with tempfile.NamedTemporaryFile(suffix=".wasm", delete=False) as module_file:
        module_file.write(MODULE)
        module_path = module_file.name
    process = subprocess.Popen(
        [executable, "--rsp", str(port), module_path, "--entry", "run"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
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
            assert exchange(sock, "qSupported:swbreak+").startswith("PacketSize=")
            assert exchange(sock, "?").startswith("T05thread:01;")
            call_stack_reply = exchange(sock, "qWasmCallStack:1")
            assert len(call_stack_reply) == 16 and call_stack_reply.endswith("40")
            assert exchange(sock, "qXfer:libraries:read::0,fff").startswith("l<library-list>")
            assert exchange(sock, "qXfer:features:read:target.xml:0,fff").startswith("l<")
            assert len(exchange(sock, "g")) == 32
            assert exchange(sock, "M0,4:2a000000") == "OK"
            assert exchange(sock, "m0,4") == "2a000000"
            assert exchange(sock, "mffff,4") == "E01"
            assert exchange(sock, "Z0,1,1") == "OK"
            assert exchange(sock, "s").startswith("T05thread:01;")
            pc_reply = exchange(sock, "g")
            assert pc_reply.endswith("03000000")
            assert exchange(sock, "z0,1,1") == "OK"
            assert exchange(sock, "c").startswith("T05thread:01;")
            sock.sendall(packet("qSupported", checksum=0))
            assert sock.recv(1) == b"-"
            assert exchange(sock, "qSupported").startswith("PacketSize=")
            oversized = "x" * 5000
            sock.sendall(packet(oversized))
            assert sock.recv(1) == b"-"
            assert exchange(sock, "qSupported").startswith("PacketSize=")
    finally:
        process.terminate()
        process.wait(timeout=5)
        os.unlink(module_path)


if __name__ == "__main__":
    main(sys.argv[1])
