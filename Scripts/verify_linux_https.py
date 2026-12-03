"""Exercise JUCE HTTPS with a disposable trust root in the Linux build container."""

import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import ssl
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading


REQUEST = b'{"part":"local fixture","bpm":128}'
RESPONSE = b'{"result":"local fixture"}'


class FixtureHandler(BaseHTTPRequestHandler):
    def log_message(self, *_args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        if (self.path != "/fixture" or length != len(REQUEST)
                or self.headers.get("Content-Type") != "application/json"
                or self.rfile.read(length) != REQUEST):
            self.send_error(400)
            return
        self.server.received += 1
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(RESPONSE)))
        self.end_headers()
        self.wfile.write(RESPONSE)


class FixtureServer(ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        # A client that rejects the peer's name may reset the socket before any HTTP request.
        if not isinstance(sys.exception(), ConnectionResetError):
            super().handle_error(request, client_address)


def run(*command, env=None):
    result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=30)
    if result.returncode:
        raise RuntimeError(f"{command[0]} returned {result.returncode}\n{result.stdout}{result.stderr}")
    return result.stdout


def certificates(directory):
    ca = directory / "local-root.pem"
    ca_key = directory / "local-root.key"
    key = directory / "localhost.key"
    request = directory / "localhost.csr"
    certificate = directory / "localhost.crt"
    extensions = directory / "extensions.cnf"
    extensions.write_text("subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n", encoding="ascii")
    run("openssl", "req", "-new", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
        "-subj", "/CN=Undercut disposable HTTPS test root", "-addext", "basicConstraints=critical,CA:TRUE",
        "-addext", "keyUsage=critical,keyCertSign,cRLSign", "-keyout", ca_key, "-out", ca)
    run("openssl", "req", "-new", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=Undercut loopback",
        "-keyout", key, "-out", request)
    run("openssl", "x509", "-req", "-in", request, "-CA", ca, "-CAkey", ca_key, "-CAcreateserial",
        "-days", "1", "-extfile", extensions, "-out", certificate)
    return ca, key, certificate


def verify(app, probe):
    if not Path("/.dockerenv").is_file() or os.geteuid() != 0:
        raise RuntimeError("Run this test in a disposable root-owned Docker container.")
    digests = {}
    for executable in (app, probe):
        with executable.open("rb") as file:
            digests[executable] = hashlib.file_digest(file, "sha256").hexdigest()
        libraries = run("ldd", executable)
        if "libcurl.so." not in libraries or "not found" in libraries:
            raise RuntimeError(f"Missing the Linux HTTPS transport or its runtime libraries: {executable}")
    with TemporaryDirectory(prefix="Undercut TLS fixture ") as folder:
        ca, key, certificate = certificates(Path(folder))
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(certificate, key)
        env = {key: value for key, value in os.environ.items()
               if not key.lower().endswith("_proxy") and key not in {"SSL_CERT_FILE", "SSL_CERT_DIR", "CURL_CA_BUNDLE"}}
        env.update(NO_PROXY="*", no_proxy="*")
        with FixtureServer(("127.0.0.1", 0), FixtureHandler) as server:
            server.socket = context.wrap_socket(server.socket, server_side=True)
            server.received = 0
            port = str(server.server_port)
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            try:
                run(probe, "127.0.0.1", port, "reject", env=env)
                # This is Debian's default libcurl CA bundle inside the disposable container.
                trust = Path("/etc/ssl/certs/ca-certificates.crt")
                if not trust.is_file() or trust.is_symlink():
                    raise RuntimeError("The Debian CA bundle is unavailable in the test container.")
                original = trust.read_bytes()
                try:
                    with trust.open("ab") as file:
                        file.write(b"\n" + ca.read_bytes())
                    run(probe, "127.0.0.1", port, "accept", env=env)
                    run(probe, "localhost", port, "reject", env=env)
                finally:
                    trust.write_bytes(original)
                if server.received != 1:
                    raise RuntimeError("The HTTPS server did not receive exactly the trusted request.")
                if trust.read_bytes() != original:
                    raise RuntimeError("The disposable Debian CA bundle was not restored.")
            finally:
                server.shutdown()
                thread.join()
    for executable, digest in digests.items():
        with executable.open("rb") as file:
            if hashlib.file_digest(file, "sha256").hexdigest() != digest:
                raise RuntimeError(f"{executable} changed during HTTPS qualification.")
        print(f"{executable.name} SHA-256 {digest}")
    print("PASS Linux JUCE HTTPS POST and response, untrusted certificate rejection, and hostname rejection")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("probe", type=Path)
    args = parser.parse_args()
    verify(args.app.resolve(strict=True), args.probe.resolve(strict=True))
