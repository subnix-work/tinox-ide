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
expected = "80c1dc75cfc7c287e5ef3fd3f66afc06cbcf87d3f0e5e9fd42d2ece89fff96f6"
if hashlib.sha256(payload).hexdigest() != expected:
    sys.exit("tinox.core:json:1.1.12 checksum mismatch")
with tarfile.open(fileobj=io.BytesIO(payload)) as archive:
    archive.extractall(sys.argv[2], filter="data")
