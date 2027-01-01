"""Use CLI Proxy API's published native OAuth registrations on both platforms."""

import hashlib
from pathlib import Path
import re
import sys
import urllib.request

# CLI Proxy API v8.2.0. Read only the pinned declarations, never run upstream code.
revision = "96d7d7bb7bbfbd0501eb384e91cca9237ca26ac6"
digest = "5414b42aec69b0325dfa2be66822e67d908501e353b990733d40411a3f0b5af6"
url = f"https://raw.githubusercontent.com/router-for-me/CLIProxyAPI/{revision}/internal/auth/antigravity/constants.go"
with urllib.request.urlopen(url, timeout=30) as response:
    source = response.read()
if hashlib.sha256(source).hexdigest() != digest:
    sys.exit("Unexpected CLI Proxy API client metadata checksum")

fields = dict(re.findall(r'^\s*(\w+)\s*=\s*("[^"]+"|\d+)$', source.decode(), re.MULTILINE))
names = ("ClientID", "ClientSecret", "UnifiedClientID", "UnifiedClientSecret", "FlexibleAPIScope", "CallbackPort")
out = Path(sys.argv[1])
out.parent.mkdir(parents=True, exist_ok=True)
if out.suffix == ".kt":
    header = "package app.speecher.protocol\n\ninternal object AntigravityClients {\n"
    declaration = "    const val {} = {}\n"
else:
    header = "#pragma once\n\nnamespace speecher::antigravity {\n"
    declaration = "inline constexpr auto {} = {};\n"
out.write_text(header + "".join(declaration.format(name, fields[name]) for name in names) + "}\n")
