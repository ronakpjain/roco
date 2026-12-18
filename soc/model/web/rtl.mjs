async function loadInstance(url, options = {}) {
  const imports = {}
  if (typeof options.instantiateWasm === 'function') {
    return new Promise((resolve) => {
      options.instantiateWasm(imports, (instance) => resolve(instance))
    })
  }
  const source = options.wasm ?? new URL(url, import.meta.url)
  if (source instanceof WebAssembly.Module) {
    return WebAssembly.instantiate(source, imports)
  }
  if (source instanceof Uint8Array || source instanceof ArrayBuffer) {
    const { instance } = await WebAssembly.instantiate(source, imports)
    return instance
  }
  const response = await fetch(source)
  if (!response.ok) throw new Error(`Cannot load ${source}`)
  const bytes = await response.arrayBuffer()
  const { instance } = await WebAssembly.instantiate(bytes, imports)
  return instance
}

export default async function createRtl(options = {}) {
  const instance = await loadInstance('./rtl.wasm', options)
  const { exports } = instance
  const { memory } = exports
  if (typeof exports.__wasm_call_ctors === 'function') exports.__wasm_call_ctors()
  let buffer = null
  let heap = null
  const api = {
    get HEAPU8() {
      if (buffer !== memory.buffer) {
        buffer = memory.buffer
        heap = new Uint8Array(buffer)
      }
      return heap
    },
  }
  for (const [name, value] of Object.entries(exports)) {
    if (typeof value === 'function') api['_' + name] = value
  }
  return api
}
