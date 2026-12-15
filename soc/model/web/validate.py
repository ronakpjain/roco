"""Validate the frozen standalone explorer before it is published."""

from base64 import b64decode
import json
from pathlib import Path
import re
import sys

path = Path(sys.argv[1] if len(sys.argv) > 1 else "roco.html")
page = path.read_text()
if not page.startswith("<!doctype html>"):
    raise SystemExit(f"{path}: missing HTML document")
if len(page) < 1024 * 1024:
    raise SystemExit(f"{path}: unexpectedly small ({len(page)} bytes)")

for marker in (
    'src="app.js"',
    'href="style.css"',
    'src="xterm.js"',
    'href="xterm.css"',
):
    if marker in page:
        raise SystemExit(f"{path}: unresolved external asset {marker}")
if page.count("window.rocoBundle =") != 1:
    raise SystemExit(f"{path}: missing standalone bundle loader")

match = re.search(r"const assets = (\{.*?\})\n+function bytes", page, re.S)
if not match:
    raise SystemExit(f"{path}: embedded asset table not found")
assets = json.loads(match.group(1))
required = (
    "model.wasm",
    "rtl.wasm",
    "hello.bin",
    "duet.bin",
    "os.bin",
    "os.json",
    "topology.json",
)
for name in required:
    if name not in assets:
        raise SystemExit(f"{path}: missing embedded asset {name}")
    try:
        data = b64decode(assets[name], validate=True)
    except Exception as error:
        raise SystemExit(f"{path}: invalid base64 for {name}: {error}") from error
    if not data:
        raise SystemExit(f"{path}: empty embedded asset {name}")
    if name.endswith(".wasm") and (len(data) < 8 or data[:4] != b"\0asm" or data[4:8] != b"\x01\0\0\0"):
        raise SystemExit(f"{path}: invalid WebAssembly module {name}")

topology = json.loads(b64decode(assets["topology.json"], validate=True))
for field in ("names", "input", "direction", "modules"):
    if not topology.get(field):
        raise SystemExit(f"{path}: topology.json has no {field}")
if not any("u_hart0" in name for name in topology["modules"]):
    raise SystemExit(f"{path}: topology.json is missing the elaborated SoC")

symbols = json.loads(b64decode(assets["os.json"], validate=True))
for field in ("page_tables", "job_state", "proc_brk", "MAX_PROCS"):
    if field not in symbols:
        raise SystemExit(f"{path}: os.json is missing {field}")

imports_match = re.search(
    r'<script type="importmap">(.*?)</script>', page, re.S
)
if not imports_match:
    raise SystemExit(f"{path}: import map not found")
imports = json.loads(imports_match.group(1))["imports"]
for name in (
    "roco-signals.js",
    "roco-detail.js",
    "./pipeline.js",
    "./soc.js",
    "./os.js",
    "./model.mjs",
    "./rtl.mjs",
):
    entry = imports.get(name)
    if not entry or not entry.startswith("data:text/javascript;base64,"):
        raise SystemExit(f"{path}: missing embedded module {name}")
    module = b64decode(entry.split(",", 1)[1], validate=True)
    if not module:
        raise SystemExit(f"{path}: empty embedded module {name}")

print(f"{path}: {len(page)} bytes, {len(assets)} assets, {len(imports)} modules")
