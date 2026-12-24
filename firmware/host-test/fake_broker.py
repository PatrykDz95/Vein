#!/usr/bin/env python3
"""A tiny MQTT 3.1.1 broker for tests: takes one client, prints what it publishes.

    fake_broker.py PORT [COUNT]

Prints "PORT n" once listening, then "CONNECT client-id", "PUBLISH topic payload" for each
message, and exits after COUNT publishes (default 3) or when the client goes.
"""
import socket
import sys


def read_exact(conn, n):
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise EOFError
        data += chunk
    return data


def read_packet(conn):
    head = read_exact(conn, 1)[0]
    length, shift = 0, 0
    while True:
        b = read_exact(conn, 1)[0]
        length |= (b & 0x7F) << shift
        shift += 7
        if b < 0x80:
            break
    return head, read_exact(conn, length)


def field(body, at):
    n = int.from_bytes(body[at:at + 2], "big")
    return body[at + 2:at + 2 + n], at + 2 + n


def main():
    port = int(sys.argv[1])
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 3
    server = socket.socket()
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(("127.0.0.1", port))
    server.listen(1)
    print("PORT", port, flush=True)
    server.settimeout(60)
    conn, _ = server.accept()
    conn.settimeout(60)
    published = 0
    try:
        while published < count:
            head, body = read_packet(conn)
            kind = head >> 4
            if kind == 1:  # CONNECT
                _, at = field(body, 0)
                at += 4  # level, flags, keep-alive
                client, _ = field(body, at)
                print("CONNECT", client.decode(), flush=True)
                conn.sendall(bytes([0x20, 2, 0, 0]))
            elif kind == 3:  # PUBLISH
                topic, at = field(body, 0)
                if (head >> 1) & 3:
                    at += 2
                print("PUBLISH", topic.decode(), body[at:].decode(), flush=True)
                published += 1
            elif kind == 12:  # PINGREQ
                conn.sendall(bytes([0xD0, 0]))
            elif kind == 14:  # DISCONNECT
                break
    except (EOFError, ConnectionError, socket.timeout):
        pass
    conn.close()
    print("DONE", published, flush=True)


if __name__ == "__main__":
    main()
