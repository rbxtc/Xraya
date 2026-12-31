#!/usr/bin/env python3
# fake_core_ok.sh - fake xray core that passes `-test`, opens real listeners
# on the configured SOCKS/HTTP inbound ports and implements a tiny SOCKS5 and
# HTTP proxy for tests.
#
# Behavior:
#   - with -test: prints "Configuration OK." and exits 0
#   - real start: binds the socks/http ports from config.json, prints a started
#     line, then serves SOCKS5 CONNECT and answers HTTP requests with 204
#   - exits 0 on SIGTERM/SIGINT
#
# Set FAKE_CORE_REJECT_SOCKS=1 to accept TCP connections but reject SOCKS5
# authentication (used to test tunnel probe failures).

import json
import os
import selectors
import signal
import socket
import sys
import threading


class ConnectionClosed(Exception):
    pass


def recv_exact(conn, size):
    chunks = []
    remaining = size
    while remaining > 0:
        chunk = conn.recv(remaining)
        if not chunk:
            raise ConnectionClosed()
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def read_http_request(conn):
    data = b""
    while b"\r\n\r\n" not in data and len(data) < 65536:
        chunk = conn.recv(4096)
        if not chunk:
            break
        data += chunk
    return data


def send_http_204(conn):
    conn.sendall(
        b"HTTP/1.1 204 No Content\r\n"
        b"Connection: close\r\n"
        b"Content-Length: 0\r\n"
        b"\r\n"
    )


def handle_socks(conn, reject_socks, account):
    try:
        header = recv_exact(conn, 2)
        version = header[0]
        method_count = header[1]
        methods = recv_exact(conn, method_count) if method_count > 0 else b""
        if version != 5:
            return
        method = 2 if account else 0
        if reject_socks or method not in methods:
            conn.sendall(b"\x05\xff")
            return
        conn.sendall(bytes((5, method)))
        if account:
            version, length = recv_exact(conn, 2)
            username = recv_exact(conn, length)
            password = recv_exact(conn, recv_exact(conn, 1)[0])
            if version != 1 or (username, password) != account:
                conn.sendall(b"\x01\x01")
                return
            conn.sendall(b"\x01\x00")

        request = recv_exact(conn, 4)
        if request[0] != 5:
            return
        if request[1] != 1:
            conn.sendall(b"\x05\x07\x00\x01\x00\x00\x00\x00\x00\x00")
            return
        address_type = request[3]
        if address_type == 1:
            recv_exact(conn, 4)
        elif address_type == 3:
            length = recv_exact(conn, 1)[0]
            if length > 0:
                recv_exact(conn, length)
        elif address_type == 4:
            recv_exact(conn, 16)
        else:
            return
        recv_exact(conn, 2)

        conn.sendall(b"\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00")
        read_http_request(conn)
        send_http_204(conn)
    except (ConnectionClosed, OSError):
        return


def handle_http(conn):
    try:
        read_http_request(conn)
        send_http_204(conn)
    except OSError:
        return


def handle_connection(conn, mode, reject_socks, account):
    try:
        conn.settimeout(2.0)
        if mode in ("socks", "health"):
            handle_socks(conn, reject_socks, account if mode == "health" else None)
        else:
            handle_http(conn)
    finally:
        try:
            conn.close()
        except OSError:
            pass


def config_path_from_args(argv):
    try:
        index = argv.index("-c")
        return argv[index + 1]
    except (ValueError, IndexError):
        return None


def inbound_endpoint(inbound):
    protocol = inbound.get("protocol")
    port = inbound.get("port")
    if not isinstance(port, int) or port < 1 or port > 65535:
        return None
    listen = inbound.get("listen")
    if not isinstance(listen, str) or not listen:
        listen = "127.0.0.1"
    if listen in ("0.0.0.0", "::"):
        host = listen
    else:
        host = listen
    return protocol, host, port


def parse_ports(config_path):
    with open(config_path, "r", encoding="utf-8") as handle:
        config = json.load(handle)
    socks = None
    http = None
    health = None
    account = None
    for inbound in config.get("inbounds", []):
        endpoint = inbound_endpoint(inbound)
        if endpoint is None:
            continue
        protocol, host, port = endpoint
        if inbound.get("tag") == "health-in":
            health = (host, port)
            settings = inbound.get("settings", {})
            accounts = settings.get("accounts", [])
            if settings.get("auth") != "password" or len(accounts) != 1:
                raise ValueError("missing private listener account")
            account = (accounts[0]["user"].encode(), accounts[0]["pass"].encode())
        elif protocol == "socks" and socks is None:
            socks = (host, port)
        elif protocol == "http" and http is None:
            http = (host, port)
    return socks, http, health, account


def create_listener(host, port):
    family = socket.AF_INET6 if ":" in host else socket.AF_INET
    sock = socket.socket(family, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((host, port))
    sock.listen(64)
    sock.setblocking(False)
    return sock


def main():
    if "-test" in sys.argv[1:]:
        print("Xray 99.0.0-fake (fake core for tests)", flush=True)
        print("Configuration OK.", flush=True)
        return 0

    config_path = config_path_from_args(sys.argv[1:])
    if not config_path:
        print("fake core error: missing -c config path", file=sys.stderr, flush=True)
        return 1

    try:
        socks_endpoint, http_endpoint, health_endpoint, account = parse_ports(config_path)
    except (OSError, ValueError) as error:
        print(f"fake core error: invalid config: {error}", file=sys.stderr, flush=True)
        return 1
    if socks_endpoint is None or http_endpoint is None:
        print(
            "fake core error: config must define socks and http inbounds",
            file=sys.stderr,
            flush=True,
        )
        return 1

    reject_socks = os.environ.get("FAKE_CORE_REJECT_SOCKS") == "1"
    selector = selectors.DefaultSelector()
    listeners = []
    try:
        socks_listener = create_listener(*socks_endpoint)
        http_listener = create_listener(*http_endpoint)
        listeners.extend([socks_listener, http_listener])
        selector.register(socks_listener, selectors.EVENT_READ, "socks")
        selector.register(http_listener, selectors.EVENT_READ, "http")
        if health_endpoint:
            health_listener = create_listener(*health_endpoint)
            listeners.append(health_listener)
            selector.register(health_listener, selectors.EVENT_READ, "health")
    except OSError as error:
        print(f"fake core error: failed to listen: {error}", file=sys.stderr, flush=True)
        selector.close()
        for listener in listeners:
            listener.close()
        return 1

    stop_event = threading.Event()

    def request_stop(signum, frame):
        del signum, frame
        stop_event.set()

    signal.signal(signal.SIGTERM, request_stop)
    signal.signal(signal.SIGINT, request_stop)

    # Bind listeners before printing the started line so probes can connect as
    # soon as readiness probing begins.
    print("Xray 99.0.0-fake (fake core for tests)", flush=True)
    print(
        "2026-01-01 00:00:00.000000 [Warning] core: Xray 99.0.0-fake started",
        flush=True,
    )

    try:
        while not stop_event.is_set():
            try:
                events = selector.select(timeout=0.1)
            except InterruptedError:
                continue
            for key, mask in events:
                del mask
                try:
                    conn, address = key.fileobj.accept()
                except BlockingIOError:
                    continue
                del address
                threading.Thread(
                    target=handle_connection,
                    args=(conn, key.data, reject_socks, account),
                    daemon=True,
                ).start()
    finally:
        selector.close()
        for listener in listeners:
            try:
                listener.close()
            except OSError:
                pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
