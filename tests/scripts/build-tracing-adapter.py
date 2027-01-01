# Copyright (c) 2027, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.
"""Build and test the optional adapter as a consumer of a staged public SDK."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("platform", help="SDK platform, e.g. linux/aarch64")
args = parser.parse_args()
sdk = root / "build/tracing-sdk"
headers = sdk / "include"
library = sdk / "lib"
headers.mkdir(parents=True, exist_ok=True)
library.mkdir(parents=True, exist_ok=True)
# copytree's dirs_exist_ok is unavailable on the OL8 system Python.
for source in (root / "include/public", root / "build/include" / args.platform / "debug/public"):
    for path in source.rglob("*"):
        target = headers / path.relative_to(source)
        if path.is_dir():
            target.mkdir(parents=True, exist_ok=True)
        elif path.is_file():
            shutil.copy2(str(path), str(target))
for path in (root / "build/lib" / args.platform / "debug").glob("*"):
    if path.is_file():
        shutil.copy2(str(path), str(library / path.name))

# Native linkers also need the SDK's transitive shared-library dependencies.
# In particular, the runner's system OpenSSL may predate the TLS SDK's version.
variable = {"darwin": "DYLD_LIBRARY_PATH", "win32": "PATH"}.get(sys.platform, "LD_LIBRARY_PATH")
os.environ[variable] = os.pathsep.join([str(library), str(root / "build/openssl/lib"),
                                      str(root / "build/openssl/bin"), os.environ.get(variable, "")])

build = root / "build/tracing-adapter"
subprocess.run(["cmake", "-S", str(root / "adapters/opentelemetry"), "-B", str(build),
                "-DCOHERENCE_ROOT=" + str(sdk),
                "-DCMAKE_PREFIX_PATH=" + str(root / "build/opentelemetry"),
                "-DCOHERENCE_TRACING_TESTS=ON", "-DCMAKE_BUILD_TYPE=Debug",
                "-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0"], check=True)
subprocess.run(["cmake", "--build", str(build), "--config", "Debug", "--parallel", "4"], check=True)
subprocess.run(["ctest", "--test-dir", str(build), "-C", "Debug", "--output-on-failure"], check=True)
name = "trace-probe.exe" if os.name == "nt" else "trace-probe"
probe = build / "Debug" / name if os.name == "nt" else build / name
shutil.copy2(str(probe), str(root / "build/bin" / args.platform / "debug" / name))
