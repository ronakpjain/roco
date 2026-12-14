"""Package the built explorer into a single offline, file://-safe HTML page."""

from base64 import b64encode
import json
from pathlib import Path

web = Path("build/web")
output = Path("roco.html")


def encode(data):
    return b64encode(data).decode("ascii")


assets = {name: encode((web / name).read_bytes())
          for name in ("model.wasm", "rtl.wasm", "hello.bin", "duet.bin", "os.bin", "os.json", "topology.json")}
imports = {}
for name in ("pipeline.js", "signals.js", "detail.js", "soc.js", "os.js", "model.mjs", "rtl.mjs"):
    # data: URLs have no relative base. Emscripten computes its script
    # directory even when instantiateWasm supplies all the bytes.
    source = (web / name).read_text().replace("import.meta.url", "document.baseURI")
    # Nested imports inside a data: module cannot resolve relative URLs.
    for dep in ("signals.js", "detail.js"):
        source = source.replace(f"'./{dep}'", f"'roco-{dep}'")
    imports["roco-" + name if name in ("signals.js", "detail.js") else "./" + name] = (
        "data:text/javascript;base64," + encode(source.encode()))

loader = """
function bytes(name) {
  return Uint8Array.from(atob(assets[name]), c => c.charCodeAt(0))
}
async function engine(name) {
  const {default: create} = await import(`./${name}.mjs`)
  const compiled = await WebAssembly.compile(bytes(name + '.wasm'))
  return create({
    instantiateWasm(imports, ready) {
      const instance = new WebAssembly.Instance(compiled, imports)
      ready(instance, compiled)
      return instance.exports
    }
  })
}
window.rocoBundle = {bytes, engine}
"""
page = (web / "index.html").read_text()
page = page.replace('<link rel="stylesheet" href="xterm.css" />',
                    f'<style>{(web / "xterm.css").read_text()}</style>')
page = page.replace('<script src="xterm.js"></script>',
                    f'<script>{(web / "xterm.js").read_text()}\n</script>')
page = page.replace('<link rel="stylesheet" href="style.css" />',
                    f'<style>{(web / "style.css").read_text()}</style>')
page = page.replace('<script type="module" src="app.js"></script>',
                    '<script type="importmap">' + json.dumps({"imports": imports}) +
                    '</script><script>\nconst assets = ' +
                    json.dumps(assets) + '\n' + loader + '</script><script type="module">\n' +
                    (web / "app.js").read_text() + '\n</script>')
if 'src="app.js"' in page or 'href="style.css"' in page or 'window.rocoBundle =' not in page:
    raise RuntimeError("Web entry point changed; check inline asset paths")
output.write_text(page)
print(output.resolve())
