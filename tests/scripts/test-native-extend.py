# Copyright (c) 2026, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.

"""Run native Extend smoke checks or all functional tests against each CE release."""

import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time


ROOT = Path(__file__).resolve().parents[2]
PORT = 20000


def run_ant(java, version, directory, *arguments, timeout=None):
    ant_home = ROOT / "tools/internal/common/ant"
    subprocess.run(
        [
            str(java),
            f"-Dant.home={ant_home}",
            "-cp",
            str(ant_home / "lib/ant-launcher.jar"),
            "org.apache.tools.ant.launch.Launcher",
            "-f",
            str(ROOT / "prj/tests/functional/build.xml"),
            f"-Dbuild.dir={directory}",
            f"-Dbuild.version_maven={version}",
            *arguments,
        ],
        cwd=str(ROOT),
        check=True,
        timeout=timeout,
    )


def wait_for_proxy(server):
    for _ in range(90):
        if server.poll() is not None:
            raise RuntimeError(f"Coherence server exited with status {server.returncode}")
        try:
            with socket.create_connection(("127.0.0.1", PORT), timeout=1):
                return
        except OSError:
            time.sleep(1)
    raise RuntimeError(f"Extend proxy did not listen on 127.0.0.1:{PORT}")


def test_smoke(java, client, library, version, directory):
    run_ant(java, version, directory, "resolve", timeout=180)

    server_log = directory / "server.log"
    with server_log.open("w", encoding="utf-8") as output:
        server = subprocess.Popen(
            [
                str(java),
                "-cp",
                str(directory / "jars/*"),
                f"-Dcoherence.cluster=cpp-extend-ci-{version}",
                "-Dcoherence.localhost=127.0.0.1",
                "-Dcoherence.wka=127.0.0.1",
                "-Dcoherence.extend.address=127.0.0.1",
                f"-Dcoherence.extend.port={PORT}",
                "-Dcoherence.extend.serializer=pof",
                "-Dcoherence.serializer=pof",
                "com.tangosol.net.DefaultCacheServer",
            ],
            stdout=output,
            stderr=subprocess.STDOUT,
            cwd=str(ROOT),
        )
        try:
            wait_for_proxy(server)
            client_env = os.environ.copy()
            library_path = {"darwin": "DYLD_LIBRARY_PATH", "win32": "PATH"}.get(
                sys.platform, "LD_LIBRARY_PATH"
            )
            client_env[library_path] = os.pathsep.join(
                value for value in (str(library), client_env.get(library_path)) if value
            )
            subprocess.run(
                [str(client), str(ROOT / "tests/compatibility/extend-cache-config.xml")],
                cwd=str(ROOT),
                env=client_env,
                check=True,
                timeout=45,
            )
        finally:
            server.terminate()
            try:
                server.wait(timeout=15)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()


def test_functional(java, client, library, version, directory):
    run_ant(
        java,
        version,
        directory,
        f"-Dbuild.bin.dir={client.parent}",
        f"-Dbuild.lib.dir={library}",
        f"-Dfunctional.logs.dir={directory}",
        "build-java",
        "test",
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("library", type=Path)
    parser.add_argument("--suite", choices=("smoke", "functional"), default="smoke")
    args = parser.parse_args()
    java = Path(os.environ["JAVA_HOME"]) / "bin" / ("java.exe" if os.name == "nt" else "java")
    client = args.client.resolve()
    library = args.library.resolve()
    test = test_functional if args.suite == "functional" else test_smoke
    failed = []
    for release in json.loads(os.environ["COHERENCE_RELEASES"]):
        version = release["version"]
        directory = ROOT / "build/native-extend" / version
        directory.mkdir(parents=True, exist_ok=True)
        print(f"Running native Extend {args.suite} tests against Coherence CE {version}", flush=True)
        try:
            test(java, client, library, version, directory)
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            print(f"Coherence CE {version}: {error}", file=sys.stderr, flush=True)
            failed.append(version)
    if failed:
        raise SystemExit(f"Native Extend failed against Coherence CE: {', '.join(failed)}")


if __name__ == "__main__":
    main()
