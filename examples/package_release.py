#!/usr/bin/env python3
# MIT License
#
# Copyright (c) 2026 Alex Reid
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

"""Sign the CI artifacts and package a DuckDB extension repository."""

import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


def sign(binary: bytes, key: Path, public_key: Path) -> bytes:
    if len(binary) < 512 or binary[-256:] != bytes(256):
        raise SystemExit("Expected a DuckDB extension with an empty signature slot")
    payload = binary[:-256]
    chunk_size = 1024 * 1024
    digest = hashlib.sha256()
    for offset in range(0, len(payload), chunk_size):
        digest.update(hashlib.sha256(payload[offset:offset + chunk_size]).digest())

    signature = subprocess.run(
        ["openssl", "pkeyutl", "-sign", "-inkey", key, "-passin", "pass:",
         "-pkeyopt", "digest:sha256"],
        input=digest.digest(), stdout=subprocess.PIPE, check=True,
    ).stdout
    if len(signature) != 256:
        raise SystemExit("DuckDB extension signing requires a 2048-bit RSA key")
    signature_path = key.parent / "extension.sig"
    signature_path.write_bytes(signature)
    subprocess.run(
        ["openssl", "pkeyutl", "-verify", "-pubin", "-inkey", public_key,
         "-sigfile", signature_path, "-pkeyopt", "digest:sha256"],
        input=digest.digest(), check=True,
    )
    return payload + signature


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("extension_name")
    parser.add_argument("duckdb_version")
    parser.add_argument("platforms", nargs="+")
    args = parser.parse_args()

    private_key = os.environ.pop("DUCKDB_EXTENSION_SIGNING_PK", "")
    if not private_key.strip():
        raise SystemExit("Set the DUCKDB_EXTENSION_SIGNING_PK secret before tagging a release")

    release = Path("release")
    repository = release / "repository"
    metadata = repository / ".well-known" / "duckdb-extension-repo.json"
    metadata.parent.mkdir(parents=True)

    with tempfile.TemporaryDirectory() as temp:
        key = Path(temp) / "signing.pem"
        key.touch(mode=0o600)
        key.write_text(private_key.rstrip() + "\n", encoding="ascii")
        public_key = Path(temp) / "public.pem"
        subprocess.run(
            ["openssl", "rsa", "-in", key, "-passin", "pass:", "-pubout", "-out", public_key],
            check=True,
        )
        metadata.write_text(
            json.dumps({"signature_keys": [public_key.read_text(encoding="ascii")]}) + "\n",
            encoding="utf-8",
        )

        for platform in args.platforms:
            artifact_dir = f"{args.extension_name}-v{args.duckdb_version}-extension-{platform}"
            artifact = Path("artifacts") / artifact_dir / f"{args.extension_name}.duckdb_extension"
            signed = sign(artifact.read_bytes(), key, public_key)
            (release / f"{args.extension_name}-{platform}.duckdb_extension").write_bytes(signed)
            destination = repository / f"v{args.duckdb_version}" / platform
            destination.mkdir(parents=True)
            with gzip.open(destination / f"{args.extension_name}.duckdb_extension.gz", "wb") as output:
                output.write(signed)


if __name__ == "__main__":
    main()
