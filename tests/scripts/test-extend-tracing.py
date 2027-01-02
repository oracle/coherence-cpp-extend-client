# Copyright (c) 2027, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.

"""Assert actual C++ -> Java proxy -> storage span relationships for every CE lane."""
import argparse
from contextlib import ExitStack
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("tls_fixture", ROOT / "tests/scripts/test-extend-tls.py")
tls = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tls)
ET.register_namespace("", "http://xmlns.oracle.com/coherence/coherence-cache-config")
NS = {"c": "http://xmlns.oracle.com/coherence/coherence-cache-config"}


def compile_exporter(java_home, fixture, servers):
    classes = fixture / "classes"
    classes.mkdir(parents=True, exist_ok=True)
    coherence = sorted(servers.glob("*/coherence.jar"))[0]
    subprocess.run([str(java_home / "bin/javac"), "--release", "17", "-cp", os.pathsep.join((str(fixture / "jars/*"), str(coherence))),
                    "-d", str(classes), str(ROOT / "tests/tracing/FileSpanExporterProvider.java"),
                    str(ROOT / "tests/tracing/TraceTestProcessor.java"),
                    str(ROOT / "tests/tracing/TracingTestServer.java")], check=True)
    service = classes / "META-INF/services/io.opentelemetry.sdk.autoconfigure.spi.traces.ConfigurableSpanExporterProvider"
    service.parent.mkdir(parents=True, exist_ok=True)
    service.write_text("tracing.FileSpanExporterProvider\n")
    security = classes / "META-INF/coherence/security-config.xml"
    security.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(str(ROOT / "tests/tracing/security-config.xml"), str(security))


def cpp_spans(path):
    spans = []
    for block in re.findall(r"\{\n  name\s*:.*?\n\}", path.read_text(), re.S):
        fields = dict(re.findall(r"^\s*(name|trace_id|span_id|parent_span_id|status)\s*:\s*([^\n]+)", block, re.M))
        spans.append({"name": fields["name"].strip(), "trace": fields["trace_id"].strip(),
                      "span": fields["span_id"].strip(), "parent": fields["parent_span_id"].strip(),
                      "status": fields["status"].strip()})
    if not spans:
        raise AssertionError(f"No exported C++ spans in {path}")
    return spans


def java_spans(path):
    if not path.exists():
        return []
    lines = path.read_text().splitlines()
    # The exporter appends whole batches; retry on a concurrently written final line.
    return [json.loads(line) for line in lines if line.endswith("}")]


def verify(cpp, proxy_path, storage_path, propagated):
    roots = [s for s in cpp if s["name"].startswith("cpp.")]
    if {s["name"] for s in roots} != {"cpp.cache.operations", "cpp.concurrent.1", "cpp.concurrent.2", "cpp.reconnect"}:
        raise AssertionError(f"Missing client operation roots: {roots}")
    if len({s["trace"] for s in roots}) != 4:
        raise AssertionError("Concurrent/reconnected operations reused another root trace")
    proxy, storage = java_spans(proxy_path), java_spans(storage_path)
    all_spans = {s["span"]: s for s in cpp + proxy + storage}
    cpp_ids = {s["span"] for s in cpp if s["name"].startswith("coherence.extend.") and s["name"].endswith(".post")}
    for root in roots:
        trace = root["trace"]
        local = [s for s in cpp if s["trace"] == trace and s["name"].startswith("coherence.extend.")]
        remote = [s for s in proxy + storage if s["trace"] == trace]
        if not propagated:
            if local or remote:
                raise AssertionError(f"Unexpected propagation in disabled/legacy lane: {root['name']}")
            continue
        receives = [s for s in proxy if s["trace"] == trace and s["parent"] in cpp_ids]
        stores = [s for s in storage if s["trace"] == trace]
        if not local or not receives or not stores:
            raise AssertionError(f"Missing C++/proxy/storage chain for {root['name']}: {len(local)}/{len(receives)}/{len(stores)}")
        # At least one actual storage operation descends through the Java proxy
        # from a C++ post span, not merely a coincident trace ID.
        def follows_proxy(span):
            seen = set()
            proxy_seen = False
            proxy_ids = {s["span"] for s in proxy if s["trace"] == trace}
            while span["parent"] in all_spans and span["parent"] not in seen:
                parent = span["parent"]
                seen.add(parent)
                proxy_seen |= parent in proxy_ids
                if parent in cpp_ids:
                    return proxy_seen
                span = all_spans[parent]
            return False
        if not any(follows_proxy(s) for s in stores):
            raise AssertionError(f"Storage has no ancestry through proxy to C++ for {root['name']}")
    if propagated:
        errors = [s for s in cpp if s["name"].startswith("coherence.extend.") and s["name"].endswith(".request") and s["status"].lower() == "error"]
        if len(errors) < 2:
            raise AssertionError("Server failure and timeout did not end error spans")
        listeners = [s for s in cpp if s["name"] == "coherence.extend.listener"]
        if not listeners or any(s["parent"] not in all_spans for s in listeners):
            raise AssertionError("Asynchronous listener spans lost their parent context")
    return {"roots": len(roots), "cpp": len(cpp), "proxy": len(proxy), "storage": len(storage),
            "propagation": propagated}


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
    cp = os.pathsep.join(map(str, (jar, args.fixture / "classes", args.fixture / "jars/*")))
    for mode in args.modes:
        directory = ROOT / "build/tracing-results" / version / mode
        directory.mkdir(parents=True, exist_ok=True)
        os.chdir(str(directory))
        tls.credentials(str(args.openssl / "bin" / ("openssl.exe" if os.name == "nt" else "openssl")))
        proxy, cluster = tls.port(), tls.cluster_port()
        tree = ET.parse("server.xml")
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
        # Remove previous exporter files before the run, retaining logs after failures.
        for name in ("proxy.jsonl", "storage.jsonl", "proxy.ready", "storage.ready"):
            if Path(name).exists():
                Path(name).unlink()
        common = [java, "-cp", cp, "-Dcoherence.cluster=cpp-tls", "-Djava.net.preferIPv4Stack=true",
                  "-Dcoherence.wka=127.0.0.1", "-Dcoherence.localhost=127.0.0.1",
                  f"-Dcoherence.clusterport={cluster}", "-Dcoherence.serializer=pof",
                  f"-Dcoherence.cacheconfig={config}",
                  "-Dcoherence.pof.config=" + (ROOT / "tests/tracing/pof-config.xml").as_uri(), f"-Dtest.proxy.port={proxy}",
                  "-Dtest.client.auth=" + ("required" if mode == "mtls" else "none"),
                  "-Dcoherence.tracing.ratio=" + ("1" if capable else "-1"),
                  "-Dotel.traces.exporter=cpp-test", "-Dotel.metrics.exporter=none", "-Dotel.logs.exporter=none",
                  "-Dotel.bsp.schedule.delay=100", "-Dotel.traces.sampler=always_on",
                  "-Dcoherence.distributed.threads.min=2", "-Dcoherence.distributed.threads.max=2"]
        with ExitStack() as stack:
            storage = stack.enter_context(tls.running(common + ["-Dcoherence.distributed.localstorage=true",
                "-Dtest.proxy.enabled=false", "-Dotel.service.name=storage", "-Dtest.traces=storage.jsonl",
                "-Dtest.ready=storage.ready", "tracing.TracingTestServer"], "storage.log"))
            server = stack.enter_context(tls.running(common + ["-Dcoherence.distributed.localstorage=false",
                "-Dtest.proxy.enabled=true", "-Dotel.service.name=proxy", "-Dtest.traces=proxy.jsonl",
                "-Dtest.ready=proxy.ready", "tracing.TracingTestServer"], "proxy.log"))
            wait_cluster(server, storage, proxy)
            for discovery in (False, True):
                tls.configure(cluster if discovery else proxy, discovery=discovery,
                              identity="client" if mode == "mtls" else None,
                              host="localhost" if discovery else "127.0.0.1")
                if mode == "plain":
                    client_config = ET.parse("client.xml")
                    tcp = client_config.find(".//tcp-initiator")
                    tcp.remove(tcp.find("socket-provider"))
                    client_config.write("client.xml")
                for enabled in (True, False):
                    label = ("discovered" if discovery else "direct") + ("-enabled" if enabled else "-disabled")
                    trace_file = Path(label + ".spans")
                    command = [str(args.client), "client.xml", str(trace_file), "enabled" if enabled else "disabled",
                               "capable" if capable else "legacy"]
                    with Path(label + ".log").open("w") as output:
                        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT, timeout=90)
                    if result.returncode:
                        raise RuntimeError(f"{version} {mode} {label}: client exit {result.returncode}; see {directory}")
                    spans = cpp_spans(trace_file)
                    for attempt in range(100):
                        try:
                            evidence = verify(spans, Path("proxy.jsonl"), Path("storage.jsonl"), enabled and capable)
                            break
                        except AssertionError:
                            if attempt == 99:
                                raise
                            time.sleep(.1)
                    Path(label + ".json").write_text(json.dumps(evidence, indent=2) + "\n")
                    print(f"TRACE_PASS {version} {mode} {label} {json.dumps(evidence)}", flush=True)
            if storage.poll() is not None or server.poll() is not None:
                raise RuntimeError("A fixture exited during trace verification")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("library", type=Path)
    parser.add_argument("openssl", type=Path)
    parser.add_argument("servers", type=Path)
    parser.add_argument("fixture", type=Path)
    parser.add_argument("--modes", nargs="+", choices=("plain", "tls", "mtls"), default=["plain", "tls", "mtls"])
    parser.add_argument("--compile-only", action="store_true")
    args = parser.parse_args()
    for name in ("client", "library", "openssl", "servers", "fixture"):
        setattr(args, name, getattr(args, name).resolve())
    if args.compile_only:
        compile_exporter(Path(os.environ["JAVA_HOME"]), args.fixture, args.servers)
        return
    path_var = {"darwin": "DYLD_LIBRARY_PATH", "win32": "PATH"}.get(sys.platform, "LD_LIBRARY_PATH")
    os.environ[path_var] = os.pathsep.join([str(args.library), str(args.openssl / "lib"), str(args.openssl / "bin"), os.environ.get(path_var, "")])
    failures = []
    for release in json.loads(os.environ["COHERENCE_RELEASES"]):
        try:
            test_release(args, release)
        except Exception as error:
            failures.append(release["version"])
            print(f"TRACE_FAIL {release['version']}: {error}", file=sys.stderr, flush=True)
    if failures:
        raise SystemExit("Trace verification failed: " + ", ".join(failures))


if __name__ == "__main__":
    main()
