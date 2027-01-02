# Copyright (c) 2026, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.

"""Test the TLS-enabled SDK with a Java Extend proxy and disposable identities."""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET


FIXTURES = Path(__file__).resolve().parents[1] / "compatibility"
HOST = "127.0.0.1"
GROUP = "X25519MLKEM768"


def port():
    with socket.socket() as listener:
        listener.bind((HOST, 0))
        return listener.getsockname()[1]


def cluster_port():
    # Coherence needs both UDP for WKA and TCP for NameService. A free
    # ephemeral TCP port alone does not establish that UDP can bind.
    for _ in range(32):
        candidate = 20000 + secrets.randbelow(10000)
        with socket.socket() as tcp, socket.socket(type=socket.SOCK_DGRAM) as udp:
            try:
                tcp.bind((HOST, candidate))
                udp.bind((HOST, candidate))
                return candidate
            except OSError:
                continue
    raise RuntimeError("No free TCP and UDP cluster port on loopback")


def wait_cluster(server, storage):
    """Return the registered Extend port for the two-member Topics and tracing fixtures."""
    for _ in range(90):
        if server.poll() is not None or storage.poll() is not None:
            raise RuntimeError("Java fixture exited; inspect proxy.log and storage.log")
        # A listening proxy can precede storage joining the service. Require
        # both members to complete a real storage operation before testing.
        if not all(Path(name).exists() for name in ("proxy.ready", "storage.ready")):
            time.sleep(1)
            continue
        endpoint = int(Path("proxy.ready").read_text().strip())
        if not 0 < endpoint < 65536:
            raise RuntimeError(f"Invalid Extend port {endpoint}")
        try:
            with socket.create_connection(("127.0.0.1", endpoint), timeout=1):
                return endpoint
        except OSError:
            time.sleep(1)
    raise RuntimeError("Java fixture readiness timed out")


def credentials(openssl):
    def run(*args):
        subprocess.run([openssl, *args], check=True, stdout=subprocess.DEVNULL)

    # The CI OpenSSL install has no global openssl.cnf.
    Path("request.cnf").write_text("[req]\ndistinguished_name=dn\n[dn]\n")
    request = ["req", "-config", "request.cnf", "-new", "-noenc", "-quiet"]
    for ca in ("ca", "other"):
        run(*request, "-newkey", "rsa:2048", "-x509", "-days", "1",
            "-subj", f"/CN={ca}", "-addext", "basicConstraints=critical,CA:TRUE",
            "-keyout", f"{ca}.key", "-out", f"{ca}.pem")
    Path("passphrase").write_text(secrets.token_hex(24))
    Path("wrong-passphrase").write_text(secrets.token_hex(24))
    for name, algorithm in [("server", "rsa:2048"), ("client", "rsa:2048"),
                            *[(f"ml{n}", f"ML-DSA-{n}") for n in (44, 65, 87)]]:
        req = request if name in ("server", "ml44") else [
            opt for opt in request if opt != "-noenc"
        ] + ["-passout", "file:passphrase"]
        run(*req, "-newkey", algorithm, "-subj", f"/CN={name}",
            "-keyout", f"{name}.key", "-out", "request.csr")
        usage = "serverAuth" if name == "server" else "clientAuth"
        Path("extensions.cnf").write_text(f"basicConstraints=CA:FALSE\nextendedKeyUsage={usage}\n"
                                          "subjectAltName=DNS:localhost,IP:127.0.0.1\n")
        run("x509", "-req", "-in", "request.csr", "-CA", "ca.pem", "-CAkey", "ca.key",
            "-days", "1", "-extfile", "extensions.cnf", "-out", f"{name}.pem")

    # CE 14.1.1 needs key stores. Use the same disposable stores on every line.
    store_password = secrets.token_hex(24)
    Path("store-password").write_text(store_password)
    export = ["pkcs12", "-export", "-passout", "file:store-password"]
    run(*export, "-in", "server.pem", "-inkey", "server.key", "-out", "server.p12")
    run(*export, "-in", "ca.pem", "-jdktrust", "anyExtendedKeyUsage", "-out", "trust.p12")
    template = (FIXTURES / "tls-server.xml").read_text()
    Path("server.xml").write_text(template.replace("@store-password@", store_password))


def configure(endpoint, discovery=False, identity=None, host="localhost", ca="ca", hybrid=True,
              key=None, timeout="8s", password="passphrase"):
    tree = ET.parse(FIXTURES / "extend-cache-config.xml")
    scheme = tree.find(".//remote-cache-scheme")
    ET.SubElement(scheme, "cluster-name").text = "cpp-tls"
    ET.SubElement(scheme, "proxy-service-name").text = "TlsProxy"
    scheme.find(".//connect-timeout").text = timeout
    tcp = scheme.find(".//tcp-initiator")
    address = tcp.find("remote-addresses")
    if discovery:
        address.tag = "name-service-addresses"
    address.find(".//port").text = str(endpoint)
    tls = ET.SubElement(ET.SubElement(tcp, "socket-provider"), "ssl")
    ET.SubElement(tls, "server-name").text = host
    ET.SubElement(tls, "require-hybrid").text = str(hybrid).lower()
    ET.SubElement(ET.SubElement(tls, "trust-manager"), "cert").text = f"{ca}.pem"
    if identity:
        manager = ET.SubElement(tls, "identity-manager")
        ET.SubElement(manager, "cert").text = f"{identity}.pem"
        ET.SubElement(manager, "key").text = f"{key or identity}.key"
        if identity != "ml44":
            ET.SubElement(manager, "password-file").text = password
    tree.write("client.xml")


@contextmanager
def running(command, log):
    with open(log, "w", encoding="utf-8") as output:
        server = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT)
        try:
            yield server
        except BaseException:
            print(Path(log).read_text(errors="replace")[-4000:], file=sys.stderr)
            raise
        finally:
            server.terminate()
            try:
                server.wait(timeout=10)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()


def exit_status(result):
    status = f"exit status {result.returncode}"
    if result.returncode < 0 and os.name != "nt":
        try:
            status += f" ({signal.Signals(-result.returncode).name})"
        except ValueError:
            pass
    return status


def probe(client, mode):
    binary = client.with_name("tls-probe" + client.suffix)
    result = subprocess.run([binary, mode, "client.xml"], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, universal_newlines=True, timeout=30)
    if result.returncode:
        raise RuntimeError(f"TLS {mode} failed with {exit_status(result)}\n{result.stdout}")
    return result.stdout


def test_signatures(client, openssl):
    # Require the peer to verify a client signature with exactly the requested
    # algorithm. Echoed application data demonstrates a completed handshake.
    for level in (44, 65, 87):
        endpoint = port()
        configure(endpoint, identity=f"ml{level}")
        command = [openssl, "s_server", "-accept", f"{HOST}:{endpoint}", "-rev",
                   "-cert", "server.pem", "-key", "server.key", "-CAfile", "ca.pem",
                   "-Verify", "1", "-verify_return_error", "-tls1_3", "-groups", GROUP,
                   "-client_sigalgs", f"mldsa{level}"]
        with running(command, "openssl.log") as server:
            for _ in range(100):
                if server.poll() is not None:
                    raise RuntimeError("OpenSSL signature test server terminated")
                if "ACCEPT" in Path("openssl.log").read_text(errors="replace"):
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError("OpenSSL signature test server never started")
            output = probe(client, "identity")
            if "Authenticated TLS exchange passed" not in output:
                raise RuntimeError(output)
            print(f"PASS ML-DSA-{level} client authentication with OpenSSL", flush=True)


def test_timeout(client):
    with socket.socket() as listener:
        listener.bind((HOST, 0))
        listener.listen()
        configure(listener.getsockname()[1], timeout="1s")
        result = subprocess.run([client, "client.xml"], stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, universal_newlines=True, timeout=10)
        if result.returncode != 1 or "TLS handshake timeout" not in result.stdout:
            raise RuntimeError(f"Missing handshake timeout with {exit_status(result)}\n{result.stdout}")
        print("PASS stalled handshake timed out", flush=True)


def test_java(client, java, classpath, mutual, legacy=False):
    auth = "required" if mutual else "none"
    proxy, cluster = port(), cluster_port()
    command = [java, "-cp", classpath, "-Dcoherence.cluster=cpp-tls",
               "-Djava.net.preferIPv4Stack=true", "-Dcoherence.wka=127.0.0.1", "-Dcoherence.localhost=127.0.0.1",
               f"-Dcoherence.clusterport={cluster}", f"-Dtest.proxy.port={proxy}",
               f"-Dtest.client.auth={auth}", "-Dcoherence.serializer=pof",
               f"-Dcoherence.cacheconfig={Path('server.xml').resolve().as_uri()}",
               "-Djavax.net.debug=ssl:handshake",
               *(['-Djdk.tls.server.protocols=TLSv1.2'] if legacy else []),
               "com.tangosol.net.DefaultCacheServer"]
    with running(command, "java.log") as server:
        for _ in range(90):
            if server.poll() is not None:
                raise RuntimeError("Java proxy terminated")
            try:
                with socket.create_connection((HOST, proxy), timeout=1):
                    break
            except OSError:
                time.sleep(1)
        else:
            raise RuntimeError("Java proxy never started")

        def attempt(label, expected=None, server_error=None, **options):
            configure(**options)
            offset = Path("java.log").stat().st_size
            result = subprocess.run([client, "client.xml"], stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, universal_newlines=True, timeout=30)
            output = result.stdout
            if expected:
                if server_error:
                    # JSSE may close TCP before the TLS alert reaches the client.
                    # Verify the rejection at its source for this attempt only.
                    with open("java.log", "rb") as trace:
                        trace.seek(offset)
                        if server_error not in trace.read():
                            raise RuntimeError(f"Missing server rejection for {label} with {exit_status(result)}\n{output}")
                if result.returncode != 1 or not re.search(expected, output, re.I):
                    raise RuntimeError(f"{label} did not reject as expected with {exit_status(result)}\n{output}")
                print(f"PASS rejected {label}", flush=True)
                return
            negotiated = "TLSv1.2" if legacy else f"TLSv1.3 group={GROUP}"
            if (result.returncode or "cache put, get and remove passed" not in output
                    or f"Extend TLS verified {negotiated}" not in output):
                raise RuntimeError(f"{label} failed with {exit_status(result)}\n{output}")
            print(f"PASS {label} {negotiated} put/get/remove", flush=True)

        if legacy:
            attempt("TLS 1.2 compatibility", endpoint=proxy, hybrid=False)
            attempt("hybrid required against TLS 1.2", "ConnectionException",
                    server_error=b"client supported protocol versions [TLSv1.3] are not accepted",
                    endpoint=proxy)
            return
        for discovery in (False, True):
            endpoint = cluster if discovery else proxy
            route = "NameService" if discovery else "direct"
            label = f"{route} {'mTLS' if mutual else 'one-way TLS'}"
            attempt(label, endpoint=endpoint, discovery=discovery,
                    host="localhost" if discovery else HOST,
                    identity="client" if mutual else None)
            if discovery:
                probe(client, "discovery-shutdown")
                print(f"PASS {label} discovery threads joined after cache operations", flush=True)
            output = probe(client, "reconnect")
            if (output.count(f"Extend TLS verified TLSv1.3 group={GROUP}") < 2
                    or "Reconnected cache put, get and remove passed" not in output):
                raise RuntimeError(f"Missing verified reconnect\n{output}")
            print(f"PASS {label} reconnect with retained handle and large value", flush=True)
            if mutual:
                attempt(label + " without client identity", "ConnectionException",
                        server_error=b"Empty client certificate chain",
                        endpoint=endpoint, discovery=discovery)
            else:
                attempt(label + " wrong host", "hostname mismatch", endpoint=endpoint,
                        discovery=discovery, host="wrong.example")
            if discovery:
                output = probe(client, "discovery-rejected")
                expected = "ConnectionException" if mutual else "hostname mismatch"
                if not re.search(expected, output, re.I):
                    raise RuntimeError(f"Missing discovery rejection\n{output}")
                print(f"PASS {label} discovery threads joined after rejection", flush=True)
        share = r'"server_share":\s*\{\s*"named group":\s*' + GROUP + r'\b'
        if not re.search(share, Path("java.log").read_text(errors="replace"), re.I):
            raise RuntimeError(f"Missing {GROUP} key share in Java ServerHello")
        attempt("untrusted CA", "TLS server verification failed", endpoint=proxy, ca="other")
        attempt("incorrect client key password", "TLS client private key failed",
                endpoint=proxy, identity="client", password="wrong-passphrase")
        attempt("mismatched client key", "TLS client private key failed",
                endpoint=proxy, identity="client", key="server")


def test_release(client, openssl, jars, java="java"):
    classpath = str(jars / "*" if jars.is_dir() else jars)
    subprocess.run([java, "-version"], check=True)
    cwd = Path.cwd()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            os.chdir(tmp)
            credentials(openssl)
            test_signatures(client, openssl)
            test_timeout(client)
            test_java(client, java, classpath, mutual=False)
            test_java(client, java, classpath, mutual=True)
            test_java(client, java, classpath, mutual=False, legacy=True)
        finally:
            os.chdir(cwd)


def test_matrix(client, openssl, jars):
    releases = json.loads(os.environ["COHERENCE_RELEASES"])
    if len(releases) != 6 or len({r["version"] for r in releases}) != 6:
        raise SystemExit("Expected six distinct Coherence CE versions")
    failed = []
    summary = ["| Coherence CE | TLS and mTLS |", "|---|---|"]
    for release in releases:
        version = release["version"]
        # CE 14.1.1 uses Subject.getSubject, which stopped working in JDK 24.
        java = "java.exe" if os.name == "nt" else "java"
        if release["line"] == "14.1.1.0.x":
            java = str(Path(os.environ["JDK21"]) / "bin" / java)
        print(f"::group::Extend TLS with Coherence CE {version} ({GROUP})", flush=True)
        try:
            test_release(client, openssl, jars / version / "coherence.jar", java)
            result = "PASS"
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            print(f"Coherence CE {version}: {error}", file=sys.stderr, flush=True)
            failed.append(version)
            result = "FAIL"
        print("::endgroup::", flush=True)
        print(f"{result} Extend TLS with Coherence CE {version} ({GROUP})", flush=True)
        summary.append(f"| {version} | {result} |")
    if "GITHUB_STEP_SUMMARY" in os.environ:
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as output:
            print(*summary, sep="\n", file=output)
    if failed:
        raise SystemExit(f"Extend TLS failed against Coherence CE: {', '.join(failed)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("library", type=Path)
    parser.add_argument("openssl_dir", type=Path)
    parser.add_argument("jars", type=Path)
    parser.add_argument("--matrix", action="store_true",
                        help="Run the COHERENCE_RELEASES matrix using JDK21 and the default JDK")
    args = parser.parse_args()
    client = args.client.resolve()
    prefix = args.openssl_dir.resolve()
    jars = args.jars.resolve()
    openssl = str(prefix / "bin" / ("openssl.exe" if os.name == "nt" else "openssl"))
    var = {"darwin": "DYLD_LIBRARY_PATH", "win32": "PATH"}.get(sys.platform, "LD_LIBRARY_PATH")
    os.environ[var] = os.pathsep.join([str(args.library.resolve()), str(prefix / "lib"),
                                      str(prefix / "bin"), os.environ.get(var, "")])
    subprocess.run([openssl, "version"], check=True)
    if args.matrix:
        test_matrix(client, openssl, jars)
    else:
        test_release(client, openssl, jars)


if __name__ == "__main__":
    main()
