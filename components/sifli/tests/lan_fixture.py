# SPDX-License-Identifier: Apache-2.0
"""Short-lived, single-board LAN fixture. No upstream DNS or HTTP forwarding."""

import base64
import hashlib
import ipaddress
import os
import socket
import socketserver
import ssl
import struct
import threading
import time
from collections import Counter
from contextlib import ExitStack
from datetime import datetime
from datetime import timedelta
from datetime import timezone
from http.server import BaseHTTPRequestHandler


def certificates(directory, domain):
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives import serialization as ser
    from cryptography.hazmat.primitives.asymmetric import ec

    now = datetime.now(timezone.utc)
    day = timedelta(days=1)

    def issue(name, parent=None, expired=False):
        key = ec.generate_private_key(ec.SECP256R1())
        subject = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, name)])
        issuer, signer = parent if parent else (None, key)
        builder = (
            x509.CertificateBuilder()
            .subject_name(subject)
            .issuer_name(issuer.subject if issuer else subject)
            .public_key(key.public_key())
            .serial_number(x509.random_serial_number())
            .not_valid_before(now - 2 * day)
            .not_valid_after(now - day if expired else now + day)
            .add_extension(x509.BasicConstraints(ca=not parent, path_length=None), critical=True)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(signer.public_key()), critical=False)
            .add_extension(
                x509.KeyUsage(True, False, False, False, False, not parent, not parent, None, None), critical=True
            )
        )
        if parent:
            builder = builder.add_extension(
                x509.SubjectAlternativeName([x509.DNSName(name)]), critical=False
            ).add_extension(x509.ExtendedKeyUsage([x509.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
        return builder.sign(signer, hashes.SHA256()), key

    root = issue('SF32 LAN root')
    (directory / 'lan_root.pem').write_bytes(root[0].public_bytes(ser.Encoding.PEM))
    contexts = {}
    for name, parent in [(domain, root), ('expired.' + domain, root), ('untrusted.' + domain, issue('Other root'))]:
        cert, key = issue(name, parent, name.startswith('expired.'))
        bundle = directory / 'leaf.pem'
        try:
            with open(bundle, 'xb', opener=lambda p, flags: os.open(p, flags, 0o600)) as f:
                f.write(cert.public_bytes(ser.Encoding.PEM))
                f.write(key.private_bytes(ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(bundle)
            contexts[name] = ctx
        finally:
            bundle.unlink(missing_ok=True)

    def choose(sock, name, original):
        sock.context = contexts.get(name, original)

    contexts[domain].sni_callback = choose
    return contexts[domain]


def dns_reply(data, domain, address):
    if len(data) < 17 or data[2] & 0xF8 or data[4:6] != b'\x00\x01':
        return None, None
    i = 12
    labels = []
    while i < len(data) and data[i]:
        length = data[i]
        if length > 63 or i + length + 1 > 255:
            return None, None
        labels.append(data[i + 1 : i + 1 + length])
        i += length + 1
    if i + 5 > len(data):
        return None, None
    host = b'.'.join(labels).lower()
    known = host in [prefix + domain.encode() for prefix in (b'', b'untrusted.', b'expired.', b'other.')]
    answer = known and data[i + 1 : i + 5] == b'\0\1\0\1'
    header = data[:2] + struct.pack('!5H', 0x8500 if known else 0x8503, 1, int(answer), 0, 0)
    payload = b'\xc0\x0c' + struct.pack('!HHIH', 1, 1, 5, 4) + socket.inet_aton(address) if answer else b''
    key = 'dns' if answer else 'nxdomain' if host == b'missing.' + domain.encode() else None
    return header + data[12 : i + 5] + payload, key


def ntp_reply(data):
    if len(data) != 48 or data[0] & 7 != 3:
        return None
    stamp = struct.pack('!Q', int((time.time() + 2208988800) * 2**32))
    return b'\x24\x02\x06\xec' + bytes(8) + b'LOCL' + stamp + data[40:48] + stamp * 2


class Datagram(socketserver.BaseRequestHandler):
    def handle(self):
        data, sock = self.request
        lab = self.server.lab
        key = self.server.kind
        if key == 'dns':
            data, key = dns_reply(data, lab.domain, lab.address)
        elif key == 'sntp':
            data = ntp_reply(data)
        elif data != b'SF32-UDP':
            return
        if data:
            if key:
                lab.record(key)
            sock.sendto(data, self.client_address)


class Echo(socketserver.StreamRequestHandler):
    def handle(self):
        if self.rfile.read(8) == b'SF32-TCP':
            self.server.lab.record('tcp')
            self.wfile.write(b'SF32-TCP')
            # Keep the connection open long enough to test receive timeout.
            self.rfile.read(1)


class Request(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def body(self):
        if self.headers.get('Transfer-Encoding', '').lower() == 'chunked':
            data = bytearray()
            while True:
                n = int(self.rfile.readline(32), 16)
                if not 0 <= n <= 1024 - len(data):
                    raise ValueError
                data.extend(self.rfile.read(n))
                if self.rfile.read(2) != b'\r\n':
                    raise ValueError
                if n == 0:
                    return bytes(data)
        size = int(self.headers.get('Content-Length', '0'))
        if not 0 <= size <= 1024:
            raise ValueError
        return self.rfile.read(size)

    def websocket(self):
        key = self.headers.get('Sec-WebSocket-Key', '')
        if self.headers.get('Upgrade', '').lower() != 'websocket' or len(key) != 24:
            return self.send_error(400)
        digest = hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()
        self.send_response(101)
        self.send_header('Upgrade', 'websocket')
        self.send_header('Connection', 'Upgrade')
        self.send_header('Sec-WebSocket-Accept', base64.b64encode(digest).decode())
        self.end_headers()
        self.close_connection = True
        for opcode, expected in [(0x81, b'OK'), (0x88, b'\x03\xe8')]:
            if self.rfile.read(2) != bytes([opcode, 0x82]):
                return
            mask = self.rfile.read(4)
            if len(mask) != 4 or self.rfile.read(2) != bytes(a ^ b for a, b in zip(expected, mask)):
                return
            if opcode == 0x88:
                self.server.lab.record('websocket')
            self.wfile.write(bytes([opcode, 2]) + expected)

    def handle_request(self):
        lab = self.server.lab
        path = self.path
        method = self.command
        tls = self.server.kind == 'https'
        if path == '/ws' and method == 'GET' and not tls:
            return self.websocket()
        try:
            data = self.body()
        except ValueError:
            return self.send_error(400)
        body = b'OK'
        code = 200
        headers = {}
        if tls:
            if method != 'GET' or path != '/secure' and path not in lab.stress:
                return self.send_error(404)
            if path in lab.stress:
                body = path.encode()
        elif path == '/rest':
            if data != (b'payload' if method in ('POST', 'PUT', 'PATCH') else b''):
                return self.send_error(400)
            if method == 'GET':
                self.methods = []
            self.methods = getattr(self, 'methods', []) + [method]
            if self.methods == ['GET', 'POST', 'PUT', 'PATCH', 'DELETE', 'HEAD']:
                lab.record('reuse')
        elif path in ('/sync', '/async'):
            if method != 'POST' or self.headers.get('Transfer-Encoding', '').lower() != 'chunked' or data != b'one-two':
                return self.send_error(400)
        elif method != 'GET':
            return self.send_error(405)
        elif path == '/time':
            body = str(time.time_ns() // 1000000).encode()
        elif path in ('/relative', '/absolute', '/manual', '/upgrade'):
            code = 301 if path == '/upgrade' else 302
            headers['Location'] = {
                '/relative': '/done',
                '/absolute': lab.http + '/done',
                '/manual': '/done',
                '/upgrade': lab.https + '/secure',
            }[path]
            body = b''
        elif path == '/stream':
            body = b'01234567' * 512
            headers['Transfer-Encoding'] = 'chunked'
        elif path == '/drop':
            lab.record('drop')
            self.close_connection = True
            return
        elif path == '/delay':
            lab.record('delay')
            time.sleep(2)
            self.close_connection = True
        elif path not in ('/done', '/query?q=a%20b%26c'):
            return self.send_error(404)
        if path != '/delay':
            lab.record(method + ' ' + path)
        self.send_response(code)
        if 'Transfer-Encoding' not in headers:
            headers['Content-Length'] = str(len(body))
        for k, v in headers.items():
            self.send_header(k, v)
        self.end_headers()
        if path == '/stream':
            for index in range(0, len(body), 512):
                self.wfile.write(b'200\r\n' + body[index : index + 512] + b'\r\n')
            self.wfile.write(b'0\r\n\r\n')
        elif method != 'HEAD':
            self.wfile.write(body)

    do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = do_HEAD = handle_request


class Server:
    allow_reuse_address = True

    def verify_request(self, request, client):
        return ipaddress.ip_address(client[0]) in self.lab.network

    def handle_error(self, request, client):
        # Never dump request data or peer addresses on the console.
        self.lab.record('closed')


class TCP(Server, socketserver.ThreadingTCPServer):
    daemon_threads = True

    def finish_request(self, request, client):
        request.settimeout(10)
        self.lab.record(self.kind + '_accept')
        if self.kind == 'https':
            try:
                with self.lab.context.wrap_socket(request, server_side=True) as channel:
                    super().finish_request(channel, client)
            except ssl.SSLError:
                self.lab.record('tls_rejected')
        else:
            super().finish_request(request, client)


class UDP(Server, socketserver.UDPServer):
    allow_reuse_address = False


class FixturePortError(OSError):
    def __init__(self, kind, port, cause):
        self.service = kind
        self.port = port
        super().__init__(cause.errno, f'Cannot bind {kind} port {port}: {cause.strerror or type(cause).__name__}')


class Lab(ExitStack):
    def __init__(
        self, interface, directory, rounds=100, domain='sf32lb57.test', http=18080, https=18443, dns=53, sntp=123
    ):
        super().__init__()
        self.address = str(interface.ip)
        self.network = interface.network
        self.domain = domain
        self.http = f'http://{domain}:{http}'
        self.https = f'https://{domain}:{https}'
        self.ports = dict(http=http, https=https, dns=dns, sntp=sntp, tcp=19001, udp=19002)
        self.context = certificates(directory, domain)
        self.lock = threading.Lock()
        self.counts = Counter()
        self.stress = {f'/stress/{r}/{i}' for r in range(1, rounds + 1) for i in (1, 2)}

    def record(self, key):
        with self.lock:
            self.counts[key] += 1

    def snapshot(self):
        with self.lock:
            return self.counts.copy()

    def __enter__(self):
        with ExitStack() as stack:
            for kind, port in self.ports.items():
                server, handler = (
                    (UDP, Datagram) if kind in ('dns', 'sntp', 'udp') else (TCP, Echo if kind == 'tcp' else Request)
                )
                while True:
                    try:
                        listener = server((self.address, port), handler)
                        break
                    except OSError as exc:
                        if isinstance(exc, PermissionError) and (kind, port) in (('dns', 53), ('sntp', 123)):
                            port = self.ports[kind] = 15000 + port
                            continue
                        raise FixturePortError(kind, port, exc) from exc
                listener.lab = self
                listener.kind = kind
                stack.callback(listener.server_close)
                thread = threading.Thread(target=listener.serve_forever, args=(0.05,), daemon=True)
                thread.start()
                stack.callback(thread.join)
                stack.callback(listener.shutdown)
            # Darwin drops SYN packets to a bound but non-listening socket.
            # Check availability, then release it so the kernel sends RST.
            with socket.socket() as reserve:
                try:
                    reserve.bind((self.address, 19003))
                except OSError as exc:
                    raise FixturePortError('TCP refusal test', 19003, exc) from exc
            self.enter_context(stack.pop_all())
        return self

    def missing(self):
        counts = self.snapshot()
        expected = {
            'GET /done': 30,
            'GET /secure': 10,
            'GET /time': 1,
            'POST /sync': 10,
            'POST /async': 10,
            'reuse': 10,
            'tls_rejected': 3,
            'drop': 1,
            'delay': 1,
            'websocket': 1,
            'tcp': 1,
        }
        expected.update(
            {'GET ' + p: 10 for p in ('/query?q=a%20b%26c', '/relative', '/absolute', '/manual', '/upgrade', '/stream')}
        )
        expected.update({m + ' /rest': 10 for m in ('GET', 'POST', 'PUT', 'PATCH', 'DELETE', 'HEAD')})
        expected.update({'GET ' + p: 1 for p in self.stress})
        return sorted(
            [key for key, n in expected.items() if counts[key] != n]
            + [key for key in ('dns', 'nxdomain', 'udp', 'sntp') if not counts[key]]
        )
