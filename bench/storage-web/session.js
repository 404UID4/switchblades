// Frame storage is owned by the module. Never cache a typed view across
// calls: the retained window can grow its heap during navigation.
export async function session(bytes, measure) {
  let memory
  const decode = new TextDecoder()
  function measure_text(ptr, length, size, face) {
    const text = decode.decode(new Uint8Array(memory.buffer, ptr, length))
    return measure(text, size / 16, face)
  }
  const { instance } = await WebAssembly.instantiate(bytes, { env: { measure_text } })
  const wasm = instance.exports
  memory = wasm.memory
  const allocate = (count, stride) => {
    const address = wasm.blood_alloc(count * stride, 16)
    if (!address) throw Error("Couldn’t allocate a Storage frame")
    return [address, count]
  }
  // Record sizes in libs/ui/gpu_abi.blood, in frame() argument order.
  const counts = allocate(11, 4), strokes = allocate(512, 64), clips = allocate(512, 32)
  const quads = allocate(512, 80), runs = allocate(512, 64), icons = allocate(512, 48)
  const text = allocate(65536, 1)
  const buffers = [counts, strokes, clips, quads, runs, icons, text].flat()
  const encode = new TextEncoder()
  let id = wasm.start()
  return {
    reset() { wasm.finish(id); id = wasm.start() },
    hit(x, y) { return wasm.hit(id, x, y) },
    filter(query) {
      const bytes = encode.encode(query)
      if (bytes.length > text[1]) throw Error('Filter too long')
      new Uint8Array(memory.buffer, text[0], bytes.length).set(bytes)
      wasm.filter(id, text[0], bytes.length)
    },
    frame(now, command = 0, x = -1, y = -1, snap = false, response = 0) {
      if (!wasm.frame(id, now, command, x, y, Number(snap), ...buffers, response))
        throw Error("Storage display list exceeded the demo’s capacity")
      const data = memory.buffer
      const [ns, nc, nq, nr, ni, size, active, depth, selected, zoom, querySize] = new Uint32Array(data, counts[0], 11)
      return {
        active, depth, selected, zoom,
        query: decode.decode(new Uint8Array(data, text[0] + size, querySize)),
        strokes: new Uint8Array(data, strokes[0], ns * 64),
        clips: new Uint8Array(data, clips[0], nc * 32),
        quads: new Uint8Array(data, quads[0], nq * 80),
        runs: new DataView(data, runs[0], nr * 64),
        icons: new DataView(data, icons[0], ni * 48),
        chars: new Uint8Array(data, text[0], size),
      }
    },
    finish() { wasm.finish(id) },
  }
}