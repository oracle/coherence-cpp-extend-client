# Copyright (c) 2027, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.

"""Verify private and installed public Extend Topics, durable progress and legacy isolation for every CE lane."""
import argparse
from contextlib import ExitStack
import importlib.util
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

from topic_faults import relay

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("tls_fixture", ROOT / "tests/scripts/test-extend-tls.py")
tls = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tls)
ET.register_namespace("", "http://xmlns.oracle.com/coherence/coherence-cache-config")
NS = {"c": "http://xmlns.oracle.com/coherence/coherence-cache-config"}


def wait_cluster(server, storage, endpoint):
    for _ in range(90):
        if server.poll() is not None or storage.poll() is not None:
            raise RuntimeError("Java fixture exited; inspect proxy.log and storage.log")
        # A listening proxy can precede storage joining the service. Require
        # both members to complete a real storage operation before testing.
        if not all(Path(name).exists() for name in ("proxy.ready", "storage.ready")):
            time.sleep(1)
            continue
        try:
            with socket.create_connection(("127.0.0.1", endpoint), timeout=1):
                return
        except OSError:
            time.sleep(1)
    raise RuntimeError("Java fixture readiness timed out")


def test_release(args, release):
    version = release["version"]
    capable = not version.startswith(("14.1.1-", "14.1.2-"))
    jar = args.servers / version / "coherence.jar"
    if not jar.exists():
        raise RuntimeError(f"Missing exact CE fixture: {jar}")
    java_home = Path(os.environ.get("JDK21", os.environ["JAVA_HOME"])) if version.startswith("14.1.1-") else Path(os.environ["JAVA_HOME"])
    java = str(java_home / "bin/java")

    classes = ROOT / "build/topics-results" / version / "classes"
    classes.mkdir(parents=True, exist_ok=True)
    sources = [ROOT / "tests/tracing/TracingTestServer.java"]
    if capable:
        sources.extend([ROOT / "tests/topics/TopicPeer.java", ROOT / "tests/topics/TopicFaultPeer.java",
                        ROOT / "tests/topics/TopicPayload.java"])
    subprocess.run([str(java_home / "bin/javac"), "-cp", str(jar), "-d", str(classes)] +
                   [str(src) for src in sources], check=True)
    cp = os.pathsep.join(map(str, (jar, classes)))
    for mode in args.modes:
        directory = ROOT / "build/topics-results" / version / mode
        directory.mkdir(parents=True, exist_ok=True)
        os.chdir(str(directory))
        tls.credentials(str(args.openssl / "bin" / ("openssl.exe" if os.name == "nt" else "openssl")))
        proxy, cluster = tls.port(), tls.cluster_port()
        tree = ET.parse("server.xml")

        if capable:
            tree.getroot().insert(0, ET.fromstring("<defaults><serializer>pof</serializer></defaults>"))
            tree.getroot().insert(2, ET.fromstring(
                "<topic-scheme-mapping><topic-mapping><topic-name>async-tiny-*</topic-name>"
                "<scheme-name>tiny</scheme-name></topic-mapping><topic-mapping><topic-name>*</topic-name>"
                "<scheme-name>topics</scheme-name></topic-mapping></topic-scheme-mapping>"))
            # Force a real Retry reply with an accepted prefix and an untouched suffix.
            tree.find("c:caching-schemes", NS).insert(0, ET.fromstring(
                "<paged-topic-scheme><scheme-name>tiny</scheme-name><service-name>TinyTopics</service-name>"
                "<autostart>true</autostart><channel-count>3</channel-count><page-size>64</page-size>"
                "<element-calculator>FIXED</element-calculator></paged-topic-scheme>"))
            tree.find("c:caching-schemes", NS).insert(0, ET.fromstring(
                "<paged-topic-scheme><scheme-name>topics</scheme-name><service-name>TestTopics</service-name>"
                "<channel-count>3</channel-count><autostart>true</autostart></paged-topic-scheme>"))
        scheme = tree.find(".//c:distributed-scheme", NS)
        serializer = ET.Element("{" + NS["c"] + "}serializer")
        serializer.text = "pof"
        scheme.insert(2, serializer)
        proxy_scheme = tree.find(".//c:proxy-scheme", NS)
        proxy_scheme.find("c:autostart", NS).set("system-property", "test.proxy.enabled")
        if mode == "plain":
            tcp = tree.find(".//c:tcp-acceptor", NS)
            tcp.remove(tcp.find("c:socket-provider", NS))
        tree.write("server.xml")
        config = str(Path("server.xml").resolve().as_uri())

        for pattern in ("*.ready", "*.positions", "*.verified", "fault.*"):
            for marker in Path(".").glob(pattern):
                marker.unlink()
        common = [java, "-cp", cp, "-Dcoherence.cluster=cpp-tls", "-Djava.net.preferIPv4Stack=true",
                  "-Dcoherence.wka=127.0.0.1", "-Dcoherence.localhost=127.0.0.1",
                  f"-Dcoherence.clusterport={cluster}", "-Dcoherence.serializer=pof",
                  f"-Dcoherence.cacheconfig={config}",
                  f"-Dtest.proxy.port={proxy}", "-Dtest.client.auth=" + ("required" if mode == "mtls" else "none"),
                  "-Dcoherence.distributed.threads.min=2", "-Dcoherence.distributed.threads.max=2"]
        if capable:
            common.append("-Dcoherence.pof.config=" + (ROOT / "tests/topics/pof-config.xml").as_uri())
        with ExitStack() as stack:
            def start(role, *options):
                return stack.enter_context(tls.running(common + list(options), role + ".log"))

            storage = start("storage", "-Dcoherence.distributed.localstorage=true",
                            "-Dtest.proxy.enabled=false", "-Dtest.ready=storage.ready", "tracing.TracingTestServer")
            server = start("proxy", "-Dcoherence.distributed.localstorage=false",
                           "-Dtest.proxy.enabled=true", "-Dtest.ready=proxy.ready", "tracing.TracingTestServer")
            wait_cluster(server, storage, proxy)
            if capable:
                peer = start("observer", "-Dcoherence.distributed.localstorage=false",
                             "-Dtest.proxy.enabled=false", "TopicPeer")
            for discovery in (False, True):
                tls.configure(cluster if discovery else proxy, discovery=discovery,
                              identity="client" if mode == "mtls" else None,
                              host="localhost" if discovery else "127.0.0.1")
                if mode == "plain":
                    client_config = ET.parse("client.xml")
                    tcp = client_config.find(".//tcp-initiator")
                    tcp.remove(tcp.find("socket-provider"))
                    client_config.write("client.xml")

                route = "discovered" if discovery else "direct"
                profile = "capable" if capable else "legacy"
                if capable:
                    wait_peer(peer, route + ".ready")
                log = Path(route + ".log")
                with log.open("w") as output:
                    result = subprocess.run([str(args.client), "client.xml", profile, route],
                                            stdout=output, stderr=subprocess.STDOUT, timeout=100)
                text = log.read_text(errors="replace")
                expected = "REDELIVERED_COMMITTED_EMPTY" if capable else "TOPICS_UNSUPPORTED"
                if result.returncode or "CACHE_VERIFIED" not in text or expected not in text:
                    raise RuntimeError(f"{version} {mode} {route} exit {result.returncode}\n{text[-4000:]}")
                public_probe(args.public, "client.xml", profile, route)
                if capable and mode == "plain" and not discovery:
                    example = args.client.with_name("topic-example" + args.client.suffix)
                    with Path("example.log").open("w") as output:
                        subprocess.run([str(example), "topics.xml"], stdout=output, stderr=subprocess.STDOUT,
                                       check=True, timeout=60)
                    if "Received hello" not in Path("example.log").read_text(errors="replace"):
                        raise RuntimeError("Installed example did not receive its published value")
                    print(f"EXAMPLE_PASS {version}", flush=True)
                positions = re.findall(r"^PUBLISHED (1 [0-9]+ [0-9]+)$", text, re.M)
                if capable:
                    temp = Path("positions.tmp")
                    temp.write_text("\n".join(positions) + "\n")
                    temp.replace(route + ".positions")
                    wait_peer(peer, route + ".verified")
                if storage.poll() is not None or server.poll() is not None:
                    raise RuntimeError("Fixture exited before verification")
                evidence = dict(public_api=True, batches=capable, version=version, mode=mode,
                                route=route, profile=profile, positions=positions)
                Path(route + ".json").write_text(json.dumps(evidence, indent=2) + "\n")
                if capable:
                    print(f"BATCH_PASS {version} {mode} {route}", flush=True)
                print(f"ASYNC_PASS {version} {mode} {route} {profile}", flush=True)
                print(f"TOPIC_PASS {version} {mode} {route} {profile}", flush=True)
            if capable and peer.wait(timeout=30):
                raise RuntimeError("Observer shutdown failed")
            if capable and mode == "plain":
                scenarios = (
                    ("faults", None, "TOPIC_FAULT_PASS"),
                    ("async-faults", "fault", "ASYNC_FAULT_PASS"),
                    ("async-lost-commit", "lost", "ASYNC_COMMIT_LOSS_PASS"),
                    ("async-batch-faults", "batch-fault", "BATCH_FAULT_PASS"),
                    ("async-batch-lost-commit", "batch-lost", "BATCH_COMMIT_LOSS_PASS"),
                )
                for label, profile, marker in scenarios:
                    for path in Path(".").glob("fault.*"):
                        path.unlink()
                    lose_commit = profile in ("lost", "batch-lost")
                    witness = start(label + "-witness", "-Dcoherence.distributed.localstorage=false",
                                    "-Dtest.proxy.enabled=false", "TopicFaultPeer", label)
                    wait_peer(witness, "fault.ready")
                    with relay(proxy, lose_commit) as endpoint:
                        tls.configure(endpoint)
                        client_config = ET.parse("client.xml")
                        tcp = client_config.find(".//tcp-initiator")
                        tcp.remove(tcp.find("socket-provider"))
                        client_config.write("fault.xml")
                        tcp.find(".//port").text = str(proxy)
                        client_config.write("client.xml")
                        if profile:
                            public_probe(args.public, "fault.xml", profile, label)
                        else:
                            with Path("private-fault.log").open("w") as log:
                                subprocess.run([str(args.client), "client.xml", "fault", "direct"], stdout=log,
                                               stderr=subprocess.STDOUT, check=True, timeout=90)
                    log = Path(label + "-witness.log")
                    if witness.wait(timeout=30) or "FAULTS_VERIFIED" not in log.read_text(errors="replace"):
                        raise RuntimeError("Java could not verify fault outcomes")
                    print(f"{marker} {version}", flush=True)


def public_probe(client, source, profile, route):
    config = ET.parse(source)
    root = config.getroot()
    root.remove(root.find("caching-scheme-mapping"))
    root.insert(0, ET.fromstring(
        "<topic-scheme-mapping><topic-mapping><topic-name>async-*</topic-name>"
        "<scheme-name>topics</scheme-name></topic-mapping></topic-scheme-mapping>"))
    scheme = root.find(".//remote-cache-scheme")
    scheme.tag = "remote-topic-scheme"
    scheme.find("scheme-name").text = "topics"
    scheme.find("service-name").text = "RemoteTopic"
    config.write("topics.xml")
    path = Path("async-" + route + ".log")
    with path.open("w") as log:
        result = subprocess.run([str(client), "topics.xml", profile, route],
                                stdout=log, stderr=subprocess.STDOUT, timeout=100)
    text = path.read_text(errors="replace")
    expected = {"capable": "ASYNC_ROUND_TRIP", "legacy": "ASYNC_LEGACY_CACHE_VERIFIED",
                "fault": "ASYNC_FAULTS", "lost": "ASYNC_LOST_COMMIT",
                "batch-fault": "BATCH_FAULTS", "batch-lost": "BATCH_LOST_COMMIT"}
    if profile == "capable" and "BATCH_VERIFIED" not in text:
        raise RuntimeError(f"Public batch {route} exit {result.returncode}\n{text[-4000:]}")
    if result.returncode or expected[profile] not in text:
        raise RuntimeError(f"Public API {profile} {route} exit {result.returncode}\n{text[-4000:]}")


def wait_peer(peer, marker):
    for _ in range(900):
        if Path(marker).exists():
            return
        if peer.poll() is not None:
            break
        time.sleep(.1)
    raise RuntimeError(f"Missing Java marker {marker}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("library", type=Path)
    parser.add_argument("openssl", type=Path)
    parser.add_argument("servers", type=Path)
    parser.add_argument("--modes", nargs="+", choices=("plain", "tls", "mtls"), default=["plain", "tls", "mtls"])
    args = parser.parse_args()
    for name in ("client", "library", "openssl", "servers"):
        setattr(args, name, getattr(args, name).resolve())
    args.public = args.client.with_name("async-topic-probe" + args.client.suffix)
    path_var = {"darwin": "DYLD_LIBRARY_PATH", "win32": "PATH"}.get(sys.platform, "LD_LIBRARY_PATH")
    os.environ[path_var] = os.pathsep.join([str(args.library), str(args.openssl / "lib"), str(args.openssl / "bin"), os.environ.get(path_var, "")])
    failures = []
    for release in json.loads(os.environ["COHERENCE_RELEASES"]):
        try:
            test_release(args, release)
        except Exception as error:
            failures.append(release["version"])
            print(f"TOPIC_FAIL {release['version']}: {error}", file=sys.stderr, flush=True)
    if failures:
        raise SystemExit("Topics verification failed: " + ", ".join(failures))


if __name__ == "__main__":
    main()
