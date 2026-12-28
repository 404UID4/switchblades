// Run with Bun after build.sh; this inspects the actual exported display
// lists, independently of the browser compositor and its refresh rate.
import assert from 'node:assert/strict'
import { session } from './session.js'

const directory = process.argv[2] || 'dist'
async function open(name) {
  const bytes = await Bun.file(`${directory}/${name}.wasm`).arrayBuffer()
  const module = await WebAssembly.compile(bytes)
  assert.deepEqual(WebAssembly.Module.imports(module), [
    { module: 'env', name: 'measure_text', kind: 'function' },
  ])
  return session(bytes, (text, size) => text.length * size * .52)
}
const current = await open('storage')
const before = await Bun.file(`${directory}/previous.wasm`).exists() ? await open('previous') : null
const builds = [current, before].filter(Boolean)
const begin = s => s.frame(1, 0, -1, -1, true)
const run = (time, command) => builds.map(s => s.frame(time, command, -1, -1, false, .44))
// Mask clips may change the slots assigned to the ring. Compare the
// full stroke records and the referenced clips, ignoring only slot IDs.
function ring(frame) {
  const bytes = frame.strokes.slice()
  const data = new DataView(bytes.buffer)
  const masks = []
  for (let p = 0; p < data.byteLength; p += 64) {
    const at = data.getUint32(p + 48, true) * 32
    assert(at + 32 <= frame.clips.byteLength)
    masks.push(frame.clips.slice(at, at + 32))
    data.setUint32(p + 48, 0, true)
  }
  return [bytes, masks]
}
const verify = (a,b) => {
  if (!b) return
  assert.equal(a.depth, b.depth)
  assert.equal(a.selected, b.selected)
  assert.deepEqual(ring(a), ring(b))
}
const edges = f => {
  const list = []
  const data = new DataView(f.strokes.buffer, f.strokes.byteOffset, f.strokes.byteLength)
  for (let p = 0; p < data.byteLength; p += 64) {
    assert.equal(data.getUint32(p + 60, true), 2)
    assert(data.getUint32(p + 48, true) < f.clips.byteLength / 32)
    if (data.getFloat32(p+20, true) === 0) continue // selection
    for (let i = 8; i < 32; i += 4) list.push(data.getFloat32(p + i, true))
  }
  return list
}
const decoder = new TextDecoder()
function runs(f) {
  const out = []
  const r = f.runs
  for (let p = 0; p < r.byteLength; p += 64) {
    const number = i => r.getFloat32(p+i, true)
    const off = r.getUint32(p+32, true)
    const label = decoder.decode(f.chars.subarray(off, off + r.getUint32(p+36, true)))
    const indexed = r.getUint8(p + 43) & 64
    const mask = indexed ? new DataView(f.clips.buffer, f.clips.byteOffset + r.getUint32(p + 16, true) * 32, 32) : null
    out.push({label, x:number(0), y:number(4), clipHeight:mask ? mask.getFloat32(12, true) : number(28),
      left:mask?.getFloat32(16, true), right:mask?.getFloat32(20, true), feather:mask?.getFloat32(24, true),
      alpha:r.getUint8(p+47), flags:r.getUint8(p+43), dx:number(48), dy:number(52), sigma:number(60)})
  }
  return out
}
function center(f) {
  const labels = runs(f).filter(r => r.x === 507 && r.y === 239)
  assert.equal(labels.length, 1)
  assert.equal(labels[0].alpha, 255)
  return labels[0].label
}
const home = builds.map(begin)
verify(...home)
assert.equal(home[0].strokes.byteLength, 27 * 64)
assert.equal(current.hit(648,232), current.hit(50,110))
assert(current.hit(648,232))
assert.notEqual(current.hit(698,232), current.hit(648,232))
assert(!current.hit(563,232))
const click = current.hit(648,232)
let time = 2
for (const [command, depth] of [[click,1],[4,1],[1,2],[2,1],[2,0]]) {
  let prior = -1
  for (let i = 0; i <= 160; i++) {
    const [f, old] = run(time + i / 120, i === 0 ? command : 0)
    assert.equal(f.depth, depth)
    assert(f.zoom >= prior && f.zoom <= 1e6)
    if (command !== 4) {
      const phase = 2 * Math.PI * i / 120 / .44
      const progress = 1 - (1 + phase) * Math.exp(-phase)
      assert(Math.abs(f.zoom - (progress >= .9998 ? 1 : progress) * 1e6) < 2)
      if (i === 0) assert(!current.hit(55,110))
      if (old) {
        // Both builds receive the same response. Only the list changes.
        assert.equal(f.zoom, old.zoom)
        assert.deepEqual(ring(f), ring(old))
      }
      if (command === click && [14,24,36].includes(i)) {
        const labels = runs(f)
        const a = labels.find(r => r.label === 'Movies')
        const b = labels.find(r => r.label === 'Developer')
        assert.equal(a.dy, 0)
        assert.equal(b.dy, 0)
        assert.equal(b.alpha, 255)
        assert(a.clipHeight > 300 && b.clipHeight > 300)
        const t = Math.min(1, Math.max(0, (progress - .015) / .97))
        const d = t*t*(3 - 2*t)
        assert(Math.abs(b.dx - 394*(1 - d)) < .001)
        assert(Math.abs(a.dx + 394*d/3) < .001)
        assert(Math.abs(b.dx - a.right) < .001 && b.left === b.dx)
        assert(Math.abs(a.alpha - (1 - .34*d)*255) <= 1)
        if (i === 14) {
          assert.equal(a.feather, 16)
          assert.equal(b.feather, 16)
          assert(!current.hit(50,110) && current.hit(240,110))
        }
        if (i < 36) assert(labels.some(r => r.y === 212 && (r.flags & 4) && r.sigma > 0))
      }
    }
    prior = f.zoom
    if (i === 160) {
      verify(f, old)
      assert.equal(f.active, 0)
      assert.equal(f.zoom, 1e6)
      assert.equal(current.hit(563,232), depth ? 2 : 0)
    }
  }
  time += 2
}
// Change the response on a paused frame. The rows follow the ring; the readout retains its own clock.
current.reset()
begin(current)
current.frame(2, 1)
let lastZoom = 0, reading
for (const response of [.60, .56, .52, .48, .44]) {
  const frame = current.frame(2.2, 0, -1, -1, false, response)
  const phase = 2 * Math.PI * .2 / response
  const expected = 1 - (1 + phase) * Math.exp(-phase)
  assert(Math.abs(frame.zoom - expected * 1e6) < 2)
  assert(frame.zoom > lastZoom)
  const content = runs(frame).filter(r => r.x > 450 && r.y >= 210 && r.y <= 260)
  if (reading) assert.deepEqual(content, reading)
  reading = content
  const k = (expected - .015) / .97
  const x = runs(frame).find(r => r.label === 'Developer').dx
  assert(Math.abs(x - 394 * (1 - k*k*(3 - 2*k))) < .001)
  lastZoom = frame.zoom
}
for (const response of [.60, .56, .52, .48, .44]) {
  current.reset()
  begin(current)
  let last = -1
  for (let i = 0; i <= 144; i++) {
    const frame = current.frame(2 + i / 120, i ? 0 : 1, -1, -1, false, response)
    const phase = 2 * Math.PI * i / 120 / response
    const expected = 1 - (1 + phase) * Math.exp(-phase)
    assert(Math.abs(frame.zoom - (expected >= .9998 ? 1 : expected) * 1e6) < 2)
    assert(frame.zoom >= last)
    last = frame.zoom
  }
  assert.equal(last, 1e6)
}
for (const at of [.008, .04, .17, .42, .55, .82]) {
  current.reset()
  begin(current)
  current.frame(2, 1)
  const f = current.frame(2 + at)
  const snapshot = edges(f)
  const lines = frame => runs(frame).filter(r => r.x < 400 && ['Movies','Developer'].includes(r.label)).sort((a,b) => a.x - b.x || a.y - b.y || a.label.localeCompare(b.label))
  const earlier = lines(f)
  const g = current.frame(2.01 + at, 2)
  assert(Math.abs(f.zoom + g.zoom - 1e6) < 3)
  const after = lines(g)
  assert.equal(earlier.length, after.length)
  earlier.forEach((a,i) => {
    assert.equal(a.label, after[i].label)
    assert(Math.abs(a.alpha - after[i].alpha) <= 1 && Math.abs(a.dx - after[i].dx) < .001 && a.dy === after[i].dy)
  })
  const reversed = edges(g)
  assert.equal(reversed.length, snapshot.length)
  assert(reversed.every((v,i) => Math.abs(snapshot[i] - v) < .001))
  assert(current.frame(2.027 + at).zoom > g.zoom)
  assert.equal(current.frame(4).depth, 0)
}
current.reset()
begin(current)
assert.equal(current.frame(2, current.hit(698,232)).depth, 1)
assert.equal(current.frame(2.1, 2, -1, -1, true).active, 0)
current.reset()
const first = current.frame(1)
assert(runs(first).some(r => r.label === 'Filter files and folders…' && r.alpha < 255))
assert(first.active)
let ready, early
for (let i = 1; i <= 144; i++) {
  ready = current.frame(1 + i / 120)
  if (i === 6) {
    // The first scan fades in as one map. All child sectors already
    // reach the same edge as the settled frame, including the last sibling.
    early = edges(ready)
    assert.equal(current.hit(711,232), 19) // Library / Caches
    assert.equal(current.hit(713,232), 0)
  }
}
assert.deepEqual(early, edges(ready))
assert.equal(ready.active, 0)
assert.equal(center(ready), 'Home')
assert(runs(ready).some(r => r.label === 'Explore'))
function checkReading(frame, name, size) {
  assert.equal(center(frame), name)
  const value = runs(frame).filter(r => r.y === 212 && r.x > 480)
  assert(value.every(r => !(r.flags & 4) && !r.dy && !r.sigma))
  assert.equal(value.sort((a,b) => a.x - b.x).map(r => r.label).join(''), size)
}
assert(!runs(ready).some(r => r.label === 'Scan Disk' || r.label === 'Rescan'))
assert.equal(current.hit(600,28), 0)
assert.equal(current.hit(704,28), 0)
assert.equal(current.hit(694,438), 5)
const returns = runs(ready).filter(r => r.label === '↵')
assert.equal(returns.length, 2)
assert(returns.every(r => r.y === 428 && r.dy === 1))
checkReading(current.frame(2.21,4), 'Movies', '58.0 GB')
checkReading(current.frame(2.22,6,55,215), 'Pictures', '32.0 GB')
checkReading(current.frame(2.23,6,55,250), 'Downloads', '18.0 GB')
checkReading(current.frame(2.24,6,648,232), 'Library', '96.0 GB')
checkReading(current.frame(2.25,6,698,232), 'Caches', '18.0 GB')
checkReading(current.frame(2.26,6), 'Movies', '58.0 GB')
current.filter('libr')
const filtered = current.frame(2.3)
assert.equal(filtered.query, 'libr')
assert(!current.hit(55,146))
assert.equal(current.frame(2.31,1).query, '')
current.frame(2.45)
current.filter('dev')
const changed = current.frame(2.46)
assert.equal(changed.zoom, 1e6)
assert(!runs(changed).some(r => r.label === 'Movies'))
assert.equal(current.hit(55,110), 32)
assert.equal(current.frame(2.5,2,-1,-1,true).query, 'libr')
assert.equal(current.frame(2.6,7,-1,-1,true).depth, 1)
assert.equal(current.hit(694,438), 9)
assert.equal(center(current.frame(2.7,8,-1,-1,true)), 'Data volume')
assert.equal(center(current.frame(2.8,7,-1,-1,true)), 'Home')
assert.equal(current.hit(694,438), 5)
for (const s of builds) s.finish()
console.log(`Passed: ${builds.length} build(s), navigation, five zoom responses, paused changes, six interruptions, pointer targets, instant sizes and labels, keycaps, feathered page pushes, filter, panel and reduced motion.`)