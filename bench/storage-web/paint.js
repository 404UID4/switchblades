// The GPU consumes the same instances, clip slots and WGSL as the Linux
// launcher. System fonts and icon coverage come from the browser.
const scale = 2
const width = 750, height = 460
const decoder = new TextDecoder()
const weights = [400,500,600,700,400,300,400,400,500,400,700,400,500,300]
const font = (size, face) =>
  `${weights[face] || 400} ${size}px ${face === 4 ? 'ui-monospace, Menlo, monospace' : 'system-ui, sans-serif'}`

const metrics = document.createElement('canvas').getContext('2d')
export function measure(text, size, face) {
  metrics.font = font(size, face)
  return metrics.measureText(text).width
}

async function gpu(canvas) {
  const adapter = await navigator.gpu?.requestAdapter()
  if (!adapter) throw Error('No WebGPU adapter')
  const device = await adapter.requestDevice()
  const code = await Promise.all(['storage.wgsl', 'panel.wgsl'].map(async name => {
    const response = await fetch(name)
    if (!response.ok) throw Error(`Missing ${name}`)
    return response.text()
  }))
  const module = device.createShaderModule({ code: code.join('\n') })
  const format = navigator.gpu.getPreferredCanvasFormat()
  // An sRGB target lets fixed-function blending work in linear light.
  const target = `${format}-srgb`
  const over = { srcFactor: 'one', dstFactor: 'one-minus-src-alpha' }
  const make = (name, vertex = name) => device.createRenderPipelineAsync({
    layout: 'auto',
    vertex: { module, entryPoint: vertex + '_vs' },
    fragment: { module, entryPoint: name + '_fs',
      targets: [{ format: target, blend: { color: over, alpha: over } }] },
  })
  const [quad, stroke, panel] = await Promise.all([make('quad'), make('stroke'), make('panel', 'quad')])
  const ctx = canvas.getContext('webgpu')
  // Switchblade converts its palette to linear Display P3 before packing
  // the instances. The sRGB view supplies the transfer curve, while the
  // canvas color space tells the compositor which primaries to use.
  ctx.configure({ device, format, viewFormats: [target], alphaMode: 'premultiplied', colorSpace: 'display-p3' })
  const buffer = (size, usage = GPUBufferUsage.STORAGE) =>
    device.createBuffer({ size, usage: usage | GPUBufferUsage.COPY_DST })
  const uniform = buffer(16, GPUBufferUsage.UNIFORM)
  device.queue.writeBuffer(uniform, 0, new Float32Array([width, height, scale, 0]))
  const quads = buffer(512 * 80), strokes = buffer(512 * 64), clips = buffer(512 * 32)
  const bind = (pipeline, binding, instances) => device.createBindGroup({
    layout: pipeline.getBindGroupLayout(0),
    entries: [
      { binding: 0, resource: { buffer: uniform } },
      ...(pipeline === panel ? [] : [{ binding: 4, resource: { buffer: clips } }]),
      { binding, resource: { buffer: instances } },
    ],
  })
  const rows = bind(quad, 1, quads), plot = bind(stroke, 9, strokes)
  const rim = bind(panel, 1, quads)
  return frame => {
    const encoder = device.createCommandEncoder()
    const pass = encoder.beginRenderPass({ colorAttachments: [{
      view: ctx.getCurrentTexture().createView({ format: target }),
      loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 0],
    }] })
    device.queue.writeBuffer(clips, 0, frame.clips)
    device.queue.writeBuffer(quads, 0, frame.quads)
    device.queue.writeBuffer(strokes, 0, frame.strokes)
    // The desktop always emits the panel before the content.
    pass.setPipeline(panel)
    pass.setBindGroup(0, rim)
    pass.draw(6, 1)
    pass.setPipeline(quad)
    pass.setBindGroup(0, rows)
    pass.draw(6, frame.quads.byteLength / 80 - 1, 0, 1)
    pass.setPipeline(stroke)
    pass.setBindGroup(0, plot)
    pass.draw(6, frame.strokes.byteLength / 64)
    pass.end()
    device.queue.submit([encoder.finish()])
  }
}

function clip(c, data, p) {
  const x = data.getFloat32(p, true), y = data.getFloat32(p + 4, true)
  const w = data.getFloat32(p + 8, true), h = data.getFloat32(p + 12, true)
  if (x || y || w || h) {
    c.beginPath()
    c.rect(x, y, w, h)
    c.clip()
  }
}

// The page mask belongs to the frame. Its limits survive the tighter
// intersections used by the individual text runs.
function pageMask(frame) {
  const clips = new DataView(frame.clips.buffer, frame.clips.byteOffset, frame.clips.byteLength)
  for (let p = 0; p < clips.byteLength; p += 32) {
    if (clips.getFloat32(p + 28, true) !== -1) continue
    const left = clips.getFloat32(p + 16, true)
    return {edge: left || clips.getFloat32(p + 20, true), feather: clips.getFloat32(p + 24, true)}
  }
  return {edge: 0, feather: 0}
}

// Match the GPU's smoothstep coverage for browser glyphs, icons and shade.
// These small erase ramps leave the panel, chart, search and footer intact.
function soften(c, {edge, feather}) {
  if (!feather) return
  const ramp = (x, end) => {
    if (x === end) return
    const g = c.createLinearGradient(x, 0, end, 0)
    for (let i = 0; i <= 12; i++) {
      const t = i / 12
      g.addColorStop(t, `rgba(0,0,0,${1 - t*t*(3 - 2*t)})`)
    }
    c.fillStyle = g
    // The two inner ramps meet on one device pixel boundary.
    c.fillRect(Math.min(x, end), 50, Math.abs(x - end), 368)
  }
  c.save()
  c.globalCompositeOperation = 'destination-out'
  ramp(0, feather)
  ramp(394, 394 - feather)
  const cut = Math.round(edge * scale) / scale
  ramp(cut, Math.max(0, cut - feather))
  ramp(cut, Math.min(394, cut + feather))
  c.restore()
}
// Fallback for browsers with WebGPU disabled. Uses the same Wasm display
// list, with Canvas arcs in place of the shader's rounded sector corners.
function canvasShapes(canvas) {
  const c = canvas.getContext('2d', { colorSpace: 'display-p3' })
  c.scale(scale, scale)
  const plane = document.createElement('canvas')
  plane.width = width * scale
  plane.height = height * scale
  const rows = plane.getContext('2d', { colorSpace: 'display-p3' })
  rows.scale(scale, scale)
  const half = (data, p) => {
    const n = data.getUint16(p, true), e = (n >> 10) & 31
    return ((n & 1023) + (e ? 1024 : 0)) * 2 ** ((e || 1) - 25)
  }
  const ink = (data, p) => {
    const a = half(data, p + 6)
    if (!a) return 'transparent'
    const rgb = [0,2,4].map(i => {
      const v = half(data, p + i) / a
      return v <= .0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - .055
    })
    return `color(display-p3 ${rgb.join(' ')} / ${a})`
  }
  // The native overlay uses quad kind 7. Keep its vertical falloff on a
  // separate layer so it never erases a row underneath it.
  const layer = document.createElement('canvas')
  layer.width = plane.width
  layer.height = plane.height
  const shade = layer.getContext('2d')
  shade.scale(scale, scale)
  function shadow(data, p, x, y, w, h) {
    const span = half(data, p + 72), dim = half(data, p + 74), strength = half(data, p + 78)
    shade.clearRect(0, 0, width, height)
    const g = shade.createLinearGradient(x+w-span, 0, x+w, 0)
    for (const [t, weight] of [[0,0],[.25,.035],[.5,.14],[.75,.36],[.91,.64],[1,1]])
      g.addColorStop(t, `rgba(0,0,0,${dim + (1-dim)*strength*weight})`)
    shade.fillStyle = g
    shade.fillRect(x, y, w, h)
    const vertical = shade.createLinearGradient(0, y, 0, y+h)
    for (const t of [0, .055, .925, 1]) vertical.addColorStop(t, t > 0 && t < 1 ? 'black' : 'transparent')
    shade.globalCompositeOperation = 'destination-in'
    shade.fillStyle = vertical
    shade.fillRect(x, y, w, h)
    shade.globalCompositeOperation = 'source-over'
    rows.drawImage(layer, 0, 0, width, height)
  }
  return frame => {
    c.clearRect(0, 0, width, height)
    rows.clearRect(0, 0, width, height)
    const data = new DataView(frame.quads.buffer)
    const f = p => data.getFloat32(p, true)
    for (let p = frame.quads.byteOffset; p < frame.quads.byteOffset + frame.quads.byteLength; p += 80) {
      if (data.getUint32(p+32, true) === 7) {
        shadow(data, p, f(p), f(p+4), f(p+8), f(p+12))
        continue
      }
      const dest = p === frame.quads.byteOffset ? c : rows
      dest.save()
      clip(dest, data, p + 16)
      dest.fillStyle = ink(data, p + 56)
      dest.beginPath()
      dest.roundRect(f(p), f(p+4), f(p+8), f(p+12), half(data, p+40))
      dest.fill()
      dest.restore()
    }
    soften(rows, pageMask(frame))
    c.drawImage(plane, 0, 0, width, height)
    for (let p = frame.strokes.byteOffset; p < frame.strokes.byteOffset + frame.strokes.byteLength; p += 64) {
      const r = f(p + 16), gap = half(data, p + 38) / r
      const from = f(p + 8) + gap, to = f(p + 12) - gap
      if (!(to > from)) continue
      c.lineCap = data.getUint32(p + 56, true) & 1 ? 'round' : 'butt'
      c.strokeStyle = ink(data, p + 40)
      c.lineWidth = f(p + 24) * 2
      c.beginPath()
      c.arc(f(p), f(p+4), r, from, to)
      c.stroke()
    }
  }
}

// RUN_STORAGE_DRUM uses fade_y for vertical motion blur. Accumulate taps
// in a small scratch cell, then apply the stationary Metal drum mask.
const cell = document.createElement('canvas')
cell.width = 64
cell.height = 96
const wheel = cell.getContext('2d')
wheel.scale(scale, scale)
const stamps = new Map()
function drum(c, text, color, x, y, top, height, sigma, alpha) {
  // There are ten numeral faces per font/ink combination. Rasterize each
  // one at rest so fractional motion never rounds the baseline to a pixel.
  const key = `${c.font}/${color}/${text}`
  let stamp = stamps.get(key)
  if (!stamp) {
    stamp = cell.cloneNode()
    const g = stamp.getContext('2d')
    g.scale(scale, scale)
    g.fillStyle = color
    g.font = c.font
    g.fillText(text, 4, 24)
    stamps.set(key, stamp)
  }
  wheel.clearRect(0, 0, 32, 48)
  wheel.globalCompositeOperation = 'lighter'
  const count = sigma > .01 ? 8 : 0
  for (let k = -count; k <= count; k++) {
    const z = k * .375
    wheel.globalAlpha = count ? .14980486 * Math.exp(-.5 * z * z) : 1
    wheel.drawImage(stamp, 0, y - top - 24 + z * sigma, 32, 48)
  }
  wheel.globalAlpha = 1
  wheel.globalCompositeOperation = 'destination-in'
  const mask = wheel.createLinearGradient(0, 0, 0, height)
  for (let i = 0; i <= 32; i++) {
    const v = i / 32
    const u = Math.min(1, Math.max(0, (Math.min(v, 1 - v) - .02) / .29))
    mask.addColorStop(v, `rgba(0,0,0,${(u*u*(3-2*u)) ** 1.65})`)
  }
  wheel.fillStyle = mask
  wheel.fillRect(0, 0, 32, 48)
  c.globalAlpha = alpha
  c.drawImage(cell, x - 4, top, 32, 48)
}

function symbol(c, text, size, color) {
  c.strokeStyle = color
  c.lineWidth = 1.35
  c.lineJoin = c.lineCap = 'round'
  c.beginPath()
  if (text === 'chevron.right' || text === 'chevron.left') {
    const k = size / 9.5
    const x = (text === 'chevron.left' ? -1.6 : 1.6) * k
    c.moveTo(-x, -3.6 * k)
    c.lineTo(x, 0)
    c.lineTo(-x, 3.6 * k)
  } else if (text === 'internaldrive') {
    c.lineWidth = 1
    c.roundRect(-5.1, -.9, 10.2, 3.8, 1.3)
    c.moveTo(-5, 0)
    c.lineTo(-3.4, -3.6)
    c.lineTo(3.4, -3.6)
    c.lineTo(5, 0)
    c.moveTo(1, 1)
    c.lineTo(3, 1)
  }
  c.stroke()
}

function labels(c, frame, data, icons) {
  for (let p = 0; p < data.byteLength; p += icons ? 48 : 64) {
    const f = i => data.getFloat32(p + i, true)
    const b = i => data.getUint8(p + i)
    const x = f(0), y = f(4), w = f(8), h = f(12)
    const off = data.getUint32(p + 32, true)
    const text = decoder.decode(frame.chars.subarray(off, off + data.getUint32(p + 36, true)))
    const size = data.getUint16(p + 40, true) / 16
    const rgba = a => `rgba(${b(44)},${b(45)},${b(46)},${a * b(47) / 255})`
    c.save()
    // Resolve the page clip exactly as the desktop text and icon hosts do.
    const indexed = b(icons ? 42 : 43) & 64
    const viewport = indexed ? new DataView(frame.clips.buffer, frame.clips.byteOffset + data.getUint32(p + 16, true) * 32, 32) : data
    const start = indexed ? 0 : p + 16
    const top = viewport.getFloat32(start + 4, true), height = viewport.getFloat32(start + 12, true)
    clip(c, viewport, start)
    if (icons) {
      c.translate(x + w / 2, y + h / 2)
      symbol(c, text, size, rgba(1))
    } else {
      const align = b(43) & 3
      const dy = f(52), dx = f(48)
      c.font = font(size, b(42))
      c.textAlign = ['left', 'center', 'right'][align]
      const left = x + dx + w * align / 2, baseline = y + dy + h / 2 + size * .355
      if ((b(43) & 4) && height > 0) {
        drum(c, text, `rgb(${b(44)},${b(45)},${b(46)})`, left, baseline, top, height, f(60), b(47) / 255)
      } else {
        c.fillStyle = rgba(1)
        if (f(60) > 0 && height > 0) {
          const fade = Math.min(.5, f(60) / height)
          const gradient = c.createLinearGradient(0, top, 0, top + height)
          for (const stop of [0, fade, 1 - fade, 1])
            gradient.addColorStop(stop, rgba(stop > 0 && stop < 1 ? 1 : 0))
          c.fillStyle = gradient
        }
        c.beginPath()
        c.rect(x + dx - 1, y + dy - 1, w + 2, h + 2)
        c.clip()
        c.fillText(text, left, baseline)
      }
    }
    c.restore()
  }
}

export async function renderer(surface, overlay) {
  surface.width = overlay.width = width * scale
  surface.height = overlay.height = height * scale
  const c = overlay.getContext('2d')
  c.scale(scale, scale)
  let shapes, name
  try {
    shapes = await gpu(surface)
    name = 'WebGPU'
  } catch (error) {
    console.warn(error)
    const replacement = surface.cloneNode()
    surface.replaceWith(replacement)
    shapes = canvasShapes(replacement)
    name = 'Canvas'
  }
  return {
    name,
    draw(frame) {
      shapes(frame)
      c.clearRect(0, 0, width, height)
      labels(c, frame, frame.runs, false)
      labels(c, frame, frame.icons, true)
      soften(c, pageMask(frame))
    },
  }
}