#!/usr/bin/env python3
"""A throwaway MQTT 3.1.1 broker for trying a device's MQTT side without a real one.

`scripts/qemu.sh` boots real firmware with working outbound networking, but its MQTT client
has nowhere to talk to: no broker is a dependency of this repository. This is one, in one file
with no dependencies, and it prints what it receives:

    scripts/mqtt-sink.py serve --port 18831
    scripts/qemu.sh run jxd-r6-e1eth-lcd --daemon --wait-http 240
    curl --digest -u admin:admin -H 'Content-Type: application/json' \\
      -d '{"enabled": true, "broker": "10.0.2.2", "port": 18831}' \\
      http://127.0.0.1:8080/api/device/mqtt

`10.0.2.2` is the host as the emulated device sees it (doc/QEMU.md, MQTT). The first enable
connects at once, unless the effective topic prefix differs from the one the device started
with; a later change waits for a restart.

It is a broker only as deep as those checks go: it routes publishes to subscribers (`+` and `#`
included), keeps retained messages and replays them on subscribe, and delivers a client's will
when the connection drops without a DISCONNECT, including when the client goes silent, since
the keep-alive is enforced per packet. A client must CONNECT first, and a CONNECT with a client
ID already connected closes the older session first, its will included, as MQTT-3.1.4-2 asks.
Each client gets its packets in order from a queue of its own, and one that stops reading is
dropped instead of holding up the client that publishes. Everything is delivered at QoS 0 and
SUBACK grants 0 to say so; an inbound QoS 2 publish is dispatched at once, so at least once
rather than exactly once; there are no persistent sessions. It listens on the loopback only,
which the emulator reaches; do not `--bind` it to a network you do not own. What it prints
shows control characters as escapes.

`serve --login USER:PASSWORD` refuses any other credentials with CONNACK 5, as mosquitto 2
does under MQTT 3.1.1; `--refuse CODE` refuses every connection with that code; `--stall`
stops reading from a client once it is connected, so its socket fills up; the session ends
when the client connects again or, on Linux, closes the connection.

`pub` publishes one message, `sub` prints what a filter receives, retained messages first:

    scripts/mqtt-sink.py pub --port 18831 jxd-r6-e1eth-lcd-qemu/switch/relay_1/command ON
    scripts/mqtt-sink.py sub --port 18831 'homeassistant/#' --wait 2
"""

from __future__ import annotations

import argparse
import queue
import select
import socket
import socketserver
import sys
import threading
import time
import uuid
from pathlib import Path

CONNECT, CONNACK, PUBLISH, PUBACK = 1, 2, 3, 4
PUBREC, PUBREL, PUBCOMP = 5, 6, 7
SUBSCRIBE, SUBACK, UNSUBSCRIBE, UNSUBACK = 8, 9, 10, 11
PINGREQ, PINGRESP, DISCONNECT = 12, 13, 14

# MQTT 3.1.1, 3.2.2.3.
REFUSALS = {
    1: "unacceptable protocol version",
    2: "identifier rejected",
    3: "server unavailable",
    4: "bad user name or password",
    5: "not authorized",
}
# What a broker refuses a wrong login with: mosquitto 2 answers 5 for a wrong password, an
# unknown user and missing credentials alike.
LOGIN_REFUSAL = 5
# A stalled client's socket buffer: small, so the client's writes back up within seconds.
STALL_RCVBUF = 4096
# How much of a payload a log line shows.
SHOWN_BYTES = 200
# How long a new connection has to send its CONNECT, and a one-shot client waits for CONNACK.
CONNECT_TIMEOUT = 10.0
CONNACK_TIMEOUT = 5.0
# A client that takes no packet for this long, or lets this many wait, is dropped: one that stops
# reading must not hold up the client that publishes.
SEND_TIMEOUT = 5.0
OUTBOX_LIMIT = 1000
# The one-shot clients' keep-alive; `sub` pings at half of it.
CLIENT_KEEP_ALIVE = 60
# Once a packet has begun, how long `sub` waits for the rest of it.
PACKET_REST_TIMEOUT = 10.0

STARTED = time.monotonic()
PRINT_LOCK = threading.Lock()


def log(kind, message):
    with PRINT_LOCK:
        print(f"[{time.monotonic() - STARTED:8.2f}] {kind:<4} {message}", flush=True)


def printable(text):
    """Text with every control character as an escape, so nothing it carries drives the terminal."""
    return "".join(
        f"\\x{ord(c):02x}" if c < " " or "\x7f" <= c <= "\x9f" else c for c in text
    )


def shown(payload):
    text = printable(payload[:SHOWN_BYTES].decode("utf-8", "replace"))
    if len(payload) > SHOWN_BYTES:
        text += f"… ({len(payload)} bytes)"
    return text


# --- wire format ---------------------------------------------------------------------------


def encode_len(length):
    out = bytearray()
    while True:
        byte = length % 128
        length //= 128
        out.append(byte | 0x80 if length else byte)
        if not length:
            return bytes(out)


def encode_str(value):
    raw = value.encode()
    return len(raw).to_bytes(2, "big") + raw


def recv_by(sock, count, deadline):
    """Up to `count` bytes, waiting until `deadline` (time.monotonic(); None: no limit) at most.
    Waits in select(), so the socket's own timeout, which bounds a send, never cuts a read."""
    left = None if deadline is None else deadline - time.monotonic()
    if (left is not None and left <= 0) or not select.select([sock], [], [], left)[0]:
        raise TimeoutError
    return sock.recv(count)


def read_len(sock, deadline):
    """A remaining-length varint; None at the end of the stream."""
    multiplier, value = 1, 0
    for _ in range(4):
        byte = recv_by(sock, 1, deadline)
        if not byte:
            return None
        value += (byte[0] & 0x7F) * multiplier
        if not byte[0] & 0x80:
            return value
        multiplier *= 128
    raise ValueError("malformed remaining length")


def read_exact(sock, count, deadline=None):
    buf = bytearray()
    while len(buf) < count:
        chunk = recv_by(sock, count - len(buf), deadline)
        if not chunk:
            return None
        buf += chunk
    return bytes(buf)


def read_packet(sock, deadline=None, rest=None, limit=None):
    """(type, flags, body), or None at the end of the stream. The whole packet must be in by
    `deadline`; with `rest`, only its first byte, and the others within `rest` seconds of it,
    but not after `limit`. TimeoutError when nothing came; ValueError when a packet was cut
    short, after which the stream cannot be read on."""
    header = recv_by(sock, 1, deadline)
    if not header:
        return None
    if rest is not None:
        deadline = time.monotonic() + rest
        if limit is not None:
            deadline = min(deadline, limit)
    try:
        length = read_len(sock, deadline)
        if length is None:
            return None
        body = read_exact(sock, length, deadline) if length else b""
    except TimeoutError:
        raise ValueError("a packet cut short") from None
    if body is None:
        return None
    return header[0] >> 4, header[0] & 0x0F, body


def peer_gone(sock):
    """Whether the peer closed or reset the connection, read or not what it sent. Linux only:
    elsewhere False."""
    if not hasattr(select, "POLLRDHUP"):
        return False
    poller = select.poll()
    poller.register(sock, select.POLLRDHUP)
    return bool(poller.poll(0))


def take_str(body, offset):
    length = int.from_bytes(body[offset : offset + 2], "big")
    start = offset + 2
    return body[start : start + length].decode("utf-8", "replace"), start + length


def take_bytes(body, offset):
    length = int.from_bytes(body[offset : offset + 2], "big")
    start = offset + 2
    return body[start : start + length], start + length


def publish_packet(topic, payload, retain=False):
    body = encode_str(topic) + payload
    return bytes([PUBLISH << 4 | int(retain)]) + encode_len(len(body)) + body


def topic_matches(pattern, topic):
    if topic.startswith("$") and pattern[:1] in ("+", "#"):
        return False
    parts, segments = pattern.split("/"), topic.split("/")
    for index, part in enumerate(parts):
        if part == "#":
            return index == len(parts) - 1
        if index >= len(segments) or (part not in ("+", segments[index])):
            return False
    return len(parts) == len(segments)


# --- broker --------------------------------------------------------------------------------


class Broker:
    def __init__(self, args):
        self.watched = args.topic
        self.login = args.login
        self.refuse = args.refuse
        self.stall = args.stall
        self.retained = {}
        # The sessions past CONNECT, by client ID.
        self.sessions = {}
        self.lock = threading.Lock()
        self.takeover_lock = threading.Lock()

    def watching(self, topic):
        return not self.watched or any(topic_matches(f, topic) for f in self.watched)

    def admit(self, session):
        """Registers a session past CONNECT. An older one with its client ID is closed and its
        will sent first, all in one step: two CONNECTs racing for one ID cannot interleave, so a
        stale will never lands after the newest session's messages."""
        with self.takeover_lock:
            with self.lock:
                older = self.sessions.get(session.client_id)
                self.sessions[session.client_id] = session
            if older is None:
                return
            # The will first: once ended, the older session's own thread would send it, late.
            stale = older.take_will()
            older.end()
            log(
                "TAKE", f"{session.name()} connected again; the older session is closed"
            )
            if stale:
                log(
                    "WILL",
                    f"{session.name()} -> {printable(stale[0])} {shown(stale[1])}",
                )
                self.dispatch(*stale)

    def fresh_id(self):
        """A client ID no connected session has, for a client that sent an empty one."""
        with self.lock:
            while True:
                client_id = f"auto-{uuid.uuid4().hex}"
                if client_id not in self.sessions:
                    return client_id

    def remove(self, session):
        with self.lock:
            if self.sessions.get(session.client_id) is session:
                del self.sessions[session.client_id]

    def refusal(self, username, password):
        """The CONNACK return code for these credentials; 0 lets the client in."""
        if self.refuse:
            return self.refuse
        if self.login is not None and (username, password) != self.login:
            return LOGIN_REFUSAL
        return 0

    def dispatch(self, topic, payload, retain):
        packet = publish_packet(topic, payload)
        # Queued under the lock, so a new subscription's retained messages and the publishes
        # after it reach the subscriber in that order.
        with self.lock:
            if retain:
                if payload:
                    self.retained[topic] = payload
                else:
                    self.retained.pop(topic, None)
            for session in self.sessions.values():
                if session.subscribed_to(topic):
                    session.queue(packet)

    def subscribe(self, session, patterns, suback):
        """The filters, then the SUBACK and the retained messages they match, in one step."""
        with self.lock:
            session.filters.update(patterns)
            session.queue(suback)
            for pattern in patterns:
                for topic, payload in self.retained.items():
                    if topic_matches(pattern, topic):
                        session.queue(publish_packet(topic, payload, retain=True))

    def unsubscribe(self, session, patterns):
        with self.lock:
            session.filters.difference_update(patterns)


class Session(socketserver.BaseRequestHandler):
    def setup(self):
        self.broker = self.server.broker
        # A set: subscribing to a filter again replaces it, and one UNSUBSCRIBE removes it.
        self.filters = set()
        self.will = None
        self.will_lock = threading.Lock()
        self.client_id = None
        self.keep_alive = 0
        self.connected = False
        self.ended = threading.Event()
        self.outbox = queue.Queue()
        self.request.settimeout(SEND_TIMEOUT)

    def finish(self):
        self.end()
        # Under the takeover lock, as a takeover is: a CONNECT with this client ID waits for this
        # will to go out, so it cannot land after the new session's messages.
        with self.broker.takeover_lock:
            self.broker.remove(self)
            will = self.take_will()
            if will:
                topic, payload, retain = will
                log("WILL", f"{self.name()} -> {printable(topic)} {shown(payload)}")
                self.broker.dispatch(topic, payload, retain)

    def name(self):
        return printable(self.client_id) if self.client_id else "?"

    def take_will(self):
        with self.will_lock:
            will, self.will = self.will, None
        return will

    def end(self):
        """Ends the session from any thread: the writer stops and the reader wakes up."""
        if self.ended.is_set():
            return
        self.ended.set()
        self.outbox.put(None)
        try:
            self.request.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def queue(self, packet):
        if self.outbox.qsize() >= OUTBOX_LIMIT:
            log("DROP", f"{self.name()}: {OUTBOX_LIMIT} packets wait unread")
            self.end()
            return
        self.outbox.put(packet)

    def write(self, packet):
        """The whole packet, or False when the client does not take it within SEND_TIMEOUT, the
        socket's timeout (reads wait in select() and are not bound by it)."""
        try:
            self.request.sendall(packet)
        except OSError:
            return False
        return True

    def write_loop(self):
        while True:
            packet = self.outbox.get()
            if packet is None or self.ended.is_set():
                return
            if not self.write(packet):
                log("DROP", f"{self.name()}: took no packet for {SEND_TIMEOUT:g} s")
                self.end()
                return

    def subscribed_to(self, topic):
        return any(topic_matches(f, topic) for f in self.filters)

    def handle(self):
        while not self.ended.is_set():
            # The keep-alive counts whole packets: one trickled in a byte at a time is late too.
            if not self.connected:
                deadline = time.monotonic() + CONNECT_TIMEOUT
            elif self.keep_alive:
                deadline = time.monotonic() + self.keep_alive * 1.5
            else:
                deadline = None
            try:
                packet = read_packet(self.request, deadline)
            except (OSError, ValueError):
                # A reset peer is how an emulator usually goes away, and a silent one is timed
                # out; the will still fires from finish(). A malformed packet ends the session.
                return
            if packet is None or not self.handle_packet(*packet):
                return

    def handle_packet(self, packet_type, flags, body):
        if not self.connected:
            if packet_type == CONNECT:
                return self.on_connect(body)
            log(
                "DENY",
                f"{self.client_address[0]}: packet type {packet_type} before CONNECT; closed",
            )
            return False
        if packet_type == CONNECT:
            log("DENY", f"{self.name()}: a second CONNECT; closed")
            return False
        if packet_type == PUBLISH:
            self.on_publish(flags, body)
        elif packet_type == SUBSCRIBE:
            self.on_subscribe(body)
        elif packet_type == UNSUBSCRIBE:
            self.on_unsubscribe(body)
        elif packet_type == PUBREL:
            self.queue(bytes([PUBCOMP << 4, 2]) + body[0:2])
        elif packet_type == PINGREQ:
            self.queue(bytes([PINGRESP << 4, 0]))
        elif packet_type == DISCONNECT:
            self.take_will()  # a clean disconnect discards the will
            log("BYE", self.name())
            return False
        return True

    def on_connect(self, body):
        protocol, offset = take_str(body, 0)
        level, connect_flags = body[offset], body[offset + 1]
        keep_alive = int.from_bytes(body[offset + 2 : offset + 4], "big")
        self.client_id, offset = take_str(body, offset + 4)
        will = None
        if connect_flags & 0x04:
            will_topic, offset = take_str(body, offset)
            will_payload, offset = take_bytes(body, offset)
            will = (will_topic, will_payload, bool(connect_flags & 0x20))
        username = password = None
        if connect_flags & 0x80:
            username, offset = take_str(body, offset)
        if connect_flags & 0x40:
            password, offset = take_str(body, offset)
        described = (
            f"{self.name()} {printable(protocol)} level={level} keepalive={keep_alive}s"
            f" clean={int(bool(connect_flags & 0x02))}"
            f" will={printable(will[0]) if will else '-'}"
            f" user={printable(username) if username is not None else '-'}"
            f" password={'set' if password is not None else '-'}"
        )
        code = self.broker.refusal(username, password)
        if not code and not self.client_id:
            # MQTT-3.1.3-7/8: an empty client ID takes a clean session, and the broker names it,
            # so two such clients never replace each other.
            if not connect_flags & 0x02:
                code = 2
            else:
                self.client_id = self.broker.fresh_id()
                described = f"{self.name()} (assigned) " + described.split(" ", 1)[1]
        if code:
            self.write(bytes([CONNACK << 4, 2, 0, code]))
            log(
                "DENY",
                f"{described} -> CONNACK {code} ({REFUSALS.get(code, 'refused')})",
            )
            return False
        self.will = will
        self.keep_alive = keep_alive
        self.connected = True
        # The older session goes first, its will too, so its `offline` cannot land after this
        # one's `online`.
        self.broker.admit(self)
        threading.Thread(target=self.write_loop, daemon=True).start()
        self.queue(bytes([CONNACK << 4, 2, 0, 0]))
        log("CONN", described)
        if self.broker.stall:
            log("STAL", f"{self.name()}: no longer read")
            while not self.ended.wait(1.0):
                if peer_gone(self.request):
                    return False
            return False
        return True

    def on_publish(self, flags, body):
        topic, offset = take_str(body, 0)
        qos, retain = (flags >> 1) & 0x03, flags & 0x01
        packet_id = None
        if qos:
            packet_id = int.from_bytes(body[offset : offset + 2], "big")
            offset += 2
        payload = body[offset:]
        if self.broker.watching(topic):
            log("PUB", f"retain={retain} qos={qos} {printable(topic)} {shown(payload)}")
        if qos == 1:
            self.queue(bytes([PUBACK << 4, 2]) + packet_id.to_bytes(2, "big"))
        elif qos == 2:
            # PUBREC now and PUBCOMP on the PUBREL, but dispatched here: at least once.
            self.queue(bytes([PUBREC << 4, 2]) + packet_id.to_bytes(2, "big"))
        self.broker.dispatch(topic, payload, bool(retain))

    def on_subscribe(self, body):
        packet_id, offset = int.from_bytes(body[0:2], "big"), 2
        patterns = []
        while offset < len(body):
            pattern, offset = take_str(body, offset)
            offset += 1  # the requested QoS; everything goes out at 0
            patterns.append(pattern)
            log("SUB", f"{self.name()} {printable(pattern)}")
        suback = (
            bytes([SUBACK << 4])
            + encode_len(2 + len(patterns))
            + packet_id.to_bytes(2, "big")
            + bytes(len(patterns))
        )
        self.broker.subscribe(self, patterns, suback)

    def on_unsubscribe(self, body):
        packet_id, offset = int.from_bytes(body[0:2], "big"), 2
        patterns = []
        while offset < len(body):
            pattern, offset = take_str(body, offset)
            patterns.append(pattern)
        self.broker.unsubscribe(self, patterns)
        self.queue(bytes([UNSUBACK << 4, 2]) + packet_id.to_bytes(2, "big"))


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, address, broker):
        self.broker = broker
        super().__init__(address, Session)

    def server_bind(self):
        # On the listening socket, so an accepted one starts with the small window.
        if self.broker.stall:
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, STALL_RCVBUF)
        super().server_bind()


def serve(args):
    broker = Broker(args)
    try:
        server = Server((args.bind, args.port), broker)
    except OSError as e:
        sys.exit(f"cannot listen on {args.bind}:{args.port}: {e}")
    with server:
        watched = ", ".join(args.topic) if args.topic else "everything"
        mode = []
        if args.refuse:
            mode.append(f"refusing every connection with CONNACK {args.refuse}")
        elif args.login:
            mode.append(f"letting in {args.login[0]} only")
        if args.stall:
            mode.append("stalling every client once connected")
        log(
            "UP",
            f"{args.bind}:{args.port}, logging {watched}"
            + "".join(f"; {m}" for m in mode),
        )
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            log("DOWN", "interrupted")


# --- one-shot clients ----------------------------------------------------------------------


def connect(args, role):
    """A connected socket; the client ID is this run's own, so two runs never replace each other
    on a broker that enforces unique IDs."""
    client_id = f"mqtt-sink-{role}-{uuid.uuid4().hex[:8]}"
    sock = socket.create_connection((args.host, args.port), timeout=5)
    flags = 0x02  # clean session
    payload = encode_str(client_id)
    if args.username is not None:
        flags |= 0x80
        payload += encode_str(args.username)
    if args.password is not None:
        flags |= 0x40
        payload += encode_str(args.password)
    body = (
        encode_str("MQTT")
        + bytes([4, flags])
        + CLIENT_KEEP_ALIVE.to_bytes(2, "big")
        + payload
    )
    sock.sendall(bytes([CONNECT << 4]) + encode_len(len(body)) + body)
    try:
        connack = read_exact(sock, 4, time.monotonic() + CONNACK_TIMEOUT)
    except TimeoutError:
        sys.exit(f"the broker sent no CONNACK within {CONNACK_TIMEOUT:g} s")
    if not connack:
        sys.exit("the broker closed the connection during CONNECT")
    if connack[3]:
        sys.exit(
            f"the broker refused the connection: CONNACK {connack[3]} ({REFUSALS.get(connack[3], 'refused')})"
        )
    return sock


def publish(args):
    if args.file is not None:
        payload = Path(args.file).read_bytes()
    elif args.size is not None:
        payload = b"x" * args.size
    elif args.payload is not None:
        payload = args.payload.encode()
    else:
        sys.exit("give a payload, --size or --file")
    with connect(args, "pub") as sock:
        sock.sendall(publish_packet(args.topic, payload, retain=args.retain))
        sock.sendall(bytes([DISCONNECT << 4, 0]))
    print(
        f"published {len(payload)} bytes to {printable(args.topic)}{' (retained)' if args.retain else ''}"
    )


def subscribe(args):
    with connect(args, "sub") as sock:
        body = (1).to_bytes(2, "big") + encode_str(args.filter) + bytes([0])
        sock.sendall(bytes([SUBSCRIBE << 4 | 0x02]) + encode_len(len(body)) + body)
        deadline = time.monotonic() + args.wait
        # A ping within the keep-alive, or the broker drops a quiet subscription before --wait.
        next_ping = time.monotonic() + CLIENT_KEEP_ALIVE / 2
        received = 0
        while args.count is None or received < args.count:
            now = time.monotonic()
            if now >= deadline:
                break
            if now >= next_ping:
                sock.sendall(bytes([PINGREQ << 4, 0]))
                next_ping = now + CLIENT_KEEP_ALIVE / 2
            try:
                packet = read_packet(
                    sock,
                    min(deadline, next_ping),
                    rest=PACKET_REST_TIMEOUT,
                    limit=deadline,
                )
            except TimeoutError:
                continue
            except ValueError as e:
                if time.monotonic() >= deadline:
                    break  # --wait ran out in the middle of a packet
                sys.exit(f"the broker sent {e}")
            except OSError as e:
                sys.exit(f"the connection to the broker broke: {e}")
            if packet is None:
                break
            packet_type, flags, data = packet
            if packet_type != PUBLISH:
                continue
            topic, offset = take_str(data, 0)
            if (flags >> 1) & 0x03:
                offset += 2
            print(
                f"{'retained ' if flags & 0x01 else ''}{printable(topic)} {shown(data[offset:])}",
                flush=True,
            )
            received += 1
        sock.sendall(bytes([DISCONNECT << 4, 0]))
    print(f"{received} message(s) on {printable(args.filter)}", file=sys.stderr)


def login(value):
    user, sep, password = value.partition(":")
    if not sep or not user:
        raise argparse.ArgumentTypeError("expected USER:PASSWORD")
    return user, password


def refusal_code(value):
    code = int(value)
    if not 1 <= code <= 255:
        raise argparse.ArgumentTypeError("a CONNACK return code is 1-255")
    return code


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)

    run = commands.add_parser("serve", help="run the broker and log what arrives")
    run.add_argument(
        "--bind", default="127.0.0.1", help="listen address (default: 127.0.0.1)"
    )
    run.add_argument(
        "--port", type=int, default=1883, help="listen port (default: 1883)"
    )
    run.add_argument(
        "--topic",
        action="append",
        default=[],
        metavar="FILTER",
        help="log only publishes matching this filter (repeatable, + and # allowed)",
    )
    run.add_argument(
        "--login",
        type=login,
        metavar="USER:PASSWORD",
        help=f"refuse any other credentials with CONNACK {LOGIN_REFUSAL}",
    )
    run.add_argument(
        "--refuse",
        type=refusal_code,
        metavar="CODE",
        help="refuse every connection with this CONNACK return code (4: bad user name or password, 5: not authorized)",
    )
    run.add_argument(
        "--stall",
        action="store_true",
        help="stop reading from a client once it is connected",
    )
    run.set_defaults(func=serve)

    for name, func, text in (
        ("pub", publish, "publish one message and exit"),
        ("sub", subscribe, "print what a filter receives, retained messages first"),
    ):
        client = commands.add_parser(name, help=text)
        client.add_argument("--host", default="127.0.0.1")
        client.add_argument("--port", type=int, default=1883)
        client.add_argument("--username")
        client.add_argument("--password")
        client.set_defaults(func=func)
        if name == "pub":
            client.add_argument("topic")
            client.add_argument("payload", nargs="?")
            client.add_argument("--retain", action="store_true")
            client.add_argument(
                "--size", type=int, metavar="N", help="a payload of N bytes"
            )
            client.add_argument(
                "--file", metavar="PATH", help="the payload is this file"
            )
        else:
            client.add_argument("filter")
            client.add_argument(
                "--wait",
                type=float,
                default=2.0,
                metavar="SECONDS",
                help="how long to listen",
            )
            client.add_argument(
                "--count", type=int, metavar="N", help="stop after N messages"
            )

    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
