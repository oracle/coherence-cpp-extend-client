# Copyright (c) 2027, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.

"""Loopback relay for the Topics probes. Plaintext, one request per owner."""

from contextlib import contextmanager
from pathlib import Path
import select
import socket
import socketserver
import threading


def packed(stream):
    first = stream.read(1)
    if not first:
        return None, None
    raw = bytearray(first)
    value = raw[0] & 63
    shift = 6
    while raw[-1] & 128:
        if shift >= 32:
            raise ValueError("Oversize packed int")
        raw.append(stream.read(1)[0])
        value |= (raw[-1] & 127) << shift
        shift += 7
    return (~value if raw[0] & 64 else value), bytes(raw)


def revoke(channel):
    # Subscriber event 25/8 then allocation 25/1 with channel 1 on the same
    # live connection. Prepend both to the actual Java reply in one send.
    events = [channel + bytes.fromhex("19010a410840"),
              channel + bytes.fromhex("19010a41010c5641010140")]
    return b"".join(bytes([len(event)]) + event for event in events)


class Handler(socketserver.BaseRequestHandler):
    def handle(self):
        with socket.create_connection(("127.0.0.1", self.server.proxy), timeout=20) as java:
            with self.request.makefile("rb", buffering=0) as requests, java.makefile("rb", buffering=0) as replies:
                pending = {}
                while True:
                    ready, _, _ = select.select([self.request, java], [], [], 30)
                    if not ready:
                        raise TimeoutError("Idle fault relay")
                    for source in ready:
                        sending = source is self.request
                        stream = requests if sending else replies
                        length, prefix = packed(stream)
                        if length is None:
                            return
                        if not 0 < length <= 1048576:
                            raise ValueError("Invalid Extend length")
                        key, channel = packed(stream)
                        body = bytearray()
                        while len(body) < length - len(channel):
                            data = stream.read(length - len(channel) - len(body))
                            if not data:
                                raise EOFError("Partial frame")
                            body.extend(data)
                        op = body[0]
                        frame = prefix + channel + body
                        if sending:
                            if key and op in (7, 17, 13, 24, 26):
                                pending[key] = op
                                if op in (7, 17):
                                    self.server.mutations.append(op)
                            java.sendall(frame)
                        else:
                            if key and op == 0:
                                request = pending.pop(key, None)
                                if self.server.timing:
                                    if request == 26 and not self.server.held.is_set():
                                        Path("fault.held").touch()
                                        self.server.held.set()
                                        continue
                                    if request == 24:
                                        self.server.dropped.set()
                                        return
                                    self.request.sendall(frame)
                                    continue
                                if request == 17 and self.server.lose_commit:
                                    # Java replied, but the application cannot know its outcome.
                                    self.server.dropped.set()
                                    return
                                if request == 7 and not self.server.lose_commit:
                                    Path("fault.held").touch()
                                    self.server.held.set()
                                    continue
                                if request == 17 or (request == 13 and Path("fault.fence").exists()):
                                    self.server.fences.append(request)
                                    frame = revoke(channel) + frame
                            self.request.sendall(frame)


@contextmanager
def relay(proxy, lose_commit=False, timing=False):
    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler) as server:
        server.proxy = proxy
        server.timing = timing
        server.mutations = []
        server.fences = []
        server.held = threading.Event()
        server.lose_commit = lose_commit
        server.dropped = threading.Event()
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        try:
            yield server.server_address[1]
        finally:
            server.shutdown()
            thread.join()
    if timing:
        if not server.held.is_set() or not server.dropped.is_set() or server.mutations != [7, 17]:
            raise AssertionError(f"Missing receive or heartbeat loss, or replay {server.mutations}")
    elif lose_commit:
        if not server.dropped.is_set() or server.mutations != [7, 17] or server.fences:
            raise AssertionError(f"Missing commit loss or unexpected replay {server.mutations}")
    elif not server.held.is_set() or server.mutations != [7, 17] or server.fences != [13, 17]:
        raise AssertionError(f"Fault relay evidence {server.held.is_set()} {server.mutations} {server.fences}")
