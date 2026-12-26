# Copyright (c) 2026, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.

"""Resolve the latest Coherence CE patch for each supported Extend test line."""

import json
import re
from urllib.request import urlopen
from xml.etree import ElementTree

METADATA = "https://repo.maven.apache.org/maven2/com/oracle/coherence/ce/coherence/maven-metadata.xml"
IMAGE_REPOSITORY = "phx.ocir.io/odx-stateservice/coherence-ce"
STABLE_LINES = (
    ("14.1.1.0.x", r"14\.1\.1-0-([0-9]+)"),
    ("15.1.1.0.x", r"15\.1\.1-0-([0-9]+)"),
    ("14.1.2.0.x", r"14\.1\.2-0-([0-9]+)"),
    ("26.1.0.0.x", r"26\.1\.0-0-([0-9]+)"),
    ("26.10", r"26\.10(?:\.([0-9]+))?"),
)


def resolve(versions):
    releases = []
    for line, pattern in STABLE_LINES:
        matches = [match for version in versions if (match := re.fullmatch(pattern, version))]
        if not matches:
            raise SystemExit(f"No published Coherence CE release found for {line}")
        latest = max(matches, key=lambda match: (int(match[1] or 0), match[1] is not None))
        releases.append((line, latest[0]))

    releases.append(("27.01-SNAPSHOT", "27.01-SNAPSHOT"))
    return [
        {"line": line, "version": version, "image": f"{IMAGE_REPOSITORY}:{version}"}
        for line, version in releases
    ]


def main():
    with urlopen(METADATA, timeout=20) as response:
        metadata = ElementTree.parse(response)
    versions = [entry.text for entry in metadata.findall("./versioning/versions/version") if entry.text]
    print(json.dumps(resolve(versions), separators=(",", ":")))


if __name__ == "__main__":
    main()
