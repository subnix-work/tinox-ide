#!/usr/bin/env python3
"""Unpack the pinned tinox-central JSON dependency without build-time network access."""
import base64
import hashlib
import io
import json
from pathlib import Path
import sys
import tarfile

response = json.loads(Path(sys.argv[1]).read_text())
payload = base64.b64decode(response["contentBase64"], validate=True)
expected = "c00235ebac3c7c249369e2de9421c52578682b53343e7bc9cffdd7f1acc77a86"
if hashlib.sha256(payload).hexdigest() != expected:
    sys.exit("tinox.core:json:1.1.11 checksum mismatch")
with tarfile.open(fileobj=io.BytesIO(payload)) as archive:
    archive.extractall(sys.argv[2], filter="data")
