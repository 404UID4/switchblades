import { session } from './session.js'
import { renderer, measure } from './paint.js'

const $ = selector => document.querySelector(selector)
const panel = $('section')
const filter = $('#filter')
const pressed = (selector, on) => $(selector).setAttribute('aria-pressed', on)

async function load(name, optional = false) {
  const response = await fetch(name)
  if (optional && response.status === 404) return null
  if (!response.ok) throw Error(`Couldn’t load ${name} (${response.status})`)
  return session(await response.arrayBuffer(), measure)
}

function failed(error) {
  $('#status').dataset.error = ''
  $('#status').textContent = error.message
  console.error(error)
}

async function start() {
  const [spring, previous, painter] = await Promise.all([
    load('storage.wasm'), load('previous.wasm', true), renderer($('#surface'), $('#labels')),
  ])
  const reduced = matchMedia('(prefers-reduced-motion: reduce)')
  const builds = [spring, previous].filter(Boolean)
  $('#previous').hidden = $('#compare').hidden = !previous
  $('#status').textContent = `Blood Wasm · ${painter.name} · Demo data`

  const options = [...document.querySelectorAll('[data-zoom]')]
  const params = new URLSearchParams(location.search)
  const initial = options.find(b => b.dataset.zoom === params.get('zoom'))
  let choice = options.find(b => b.getAttribute('aria-pressed') === 'true')
  let version = 0, frames = [], speed = 1, paused = false
  let time = 1, last = null, scheduled = false, hover = null, looping = false
  let cue = 0, next = 0
  // Home → Library → Developer → Library → Home.
  const example = [[1, 1.25], [4, .42], [1, 1.35], [2, 1.3], [2, 1.55]]
  // The demo exposes the two scan commands supported by the Wasm host.
  const actions = $('#actions')
  const [rescan, disk, home] = actions.querySelectorAll('button')
  function toggleActions(atVolume = false) {
    if (!actions.hidden) {
      actions.hidden = true
      panel.focus({ preventScroll: true })
      return
    }
    loop(false)
    hover = null
    disk.hidden = atVolume
    home.hidden = !disk.hidden
    actions.hidden = false
    rescan.focus({ preventScroll: true })
  }
  actions.addEventListener('click', e => {
    e.stopPropagation()
    const button = e.target.closest('button')
    if (button) {
      toggleActions()
      dispatch(Number(button.dataset.action))
    }
  })
  document.addEventListener('pointerdown', e => {
    if (!actions.hidden && !actions.contains(e.target)) actions.hidden = true
  })
  actions.addEventListener('focusout', e => {
    if (!actions.contains(e.relatedTarget)) actions.hidden = true
  })
  function paint() {
    const frame = frames[version]
    painter.draw(frame)
    $('#back').disabled = !frame.depth
    if (filter.value !== frame.query) filter.value = frame.query
  }
  function draw(command = 0, x = -1, y = -1, snap = reduced.matches) {
    frames = builds.map(build => build.frame(time, command, x, y, snap, Number(choice.dataset.zoom)))
    paint()
  }
  function request() {
    if (scheduled) return
    scheduled = true
    requestAnimationFrame(tick)
  }
  function advance(dt) {
    time += dt
    if (looping && time >= next) {
      const [action, delay] = example[cue]
      cue = (cue + 1) % example.length
      next = time + delay
      draw(action)
    } else if (hover) {
      draw(6, ...hover)
      hover = null
    } else if (frames.some(f => f.active)) {
      draw()
    }
  }
  function tick(timestamp) {
    scheduled = false
    if (paused || document.hidden) { last = null; return }
    try {
      advance(last === null ? 0 : Math.max(0, timestamp - last) * speed / 1000)
      last = timestamp
      if (looping || hover || frames.some(f => f.active)) request()
      else last = null
    } catch (error) { failed(error) }
  }
  function loop(on) {
    looping = on
    pressed('#loop', on)
    $('#loop').textContent = on ? 'Stop loop' : 'Loop example'
  }
  function pause(on) {
    paused = on
    $('#pause').textContent = on ? 'Resume' : 'Pause'
    last = null
    if (!on) request()
  }
  function dispatch(action) {
    if (!action) return
    if (action === 5 || action === 9) return toggleActions(action === 9)
    loop(false)
    hover = null
    draw(action)
    pause(false)
  }
  function reset(play = false) {
    actions.hidden = true
    loop(play)
    hover = null
    for (const build of builds) build.reset()
    time = 1
    cue = 0
    next = time + .85
    draw()
    pause(false)
  }
  function switchTo(n, button = choice) {
    if (!builds[n]) return
    actions.hidden = true
    version = n
    pressed('#synced', n === 0)
    pressed('#previous', n === 1)
    for (const option of options) option.setAttribute('aria-pressed', option === button)
    if (choice !== button) {
      choice = button
      // Re-sample the displayed instant, including when paused mid-zoom.
      draw()
      if (!paused && frames.some(f => f.active)) request()
      return
    }
    paint()
  }
  function step() {
    pause(true)
    advance(1 / 120)
  }
  function point(event) {
    const box = $('#labels').getBoundingClientRect()
    return [(event.clientX - box.left) * 750 / box.width, (event.clientY - box.top) * 460 / box.height]
  }
  panel.addEventListener('pointermove', e => {
    if (e.pointerType === 'touch' || paused || looping || !actions.hidden) return
    hover = point(e)
    panel.style.cursor = builds[version].hit(...hover) ? 'pointer' : 'default'
    request()
  })
  panel.addEventListener('pointerleave', () => {
    if (looping || paused) return
    hover = [-1, -1]
    request()
  })
  panel.addEventListener('click', e => {
    if (e.target === filter) return
    panel.focus({ preventScroll: true })
    dispatch(builds[version].hit(...point(e)))
  })
  filter.addEventListener('input', () => {
    loop(false)
    hover = null
    for (const build of builds) build.filter(filter.value)
    draw()
    pause(false)
  })
  $('#back').onclick = () => dispatch(2)
  $('#reset').onclick = () => reset()
  $('#loop').onclick = () => looping ? loop(false) : reset(true)
  $('#crop').onclick = () => pressed('#crop', panel.classList.toggle('tight'))
  for (const button of options) button.onclick = () => switchTo(version, button)
  $('#synced').onclick = () => switchTo(0)
  $('#previous').onclick = () => switchTo(1)
  $('#pause').onclick = () => pause(!paused)
  $('#step').onclick = step
  const speeds = document.querySelectorAll('[data-speed]')
  for (const button of speeds) button.onclick = () => {
    speed = Number(button.dataset.speed)
    for (const other of speeds) other.setAttribute('aria-pressed', button === other)
  }
  // Pointer activation should leave Return available to the focused folder.
  document.addEventListener('click', e => {
    if (e.detail && e.target.closest('button')) panel.focus({ preventScroll: true })
  })
  document.addEventListener('keydown', e => {
    if (e.metaKey || e.ctrlKey || e.altKey) return
    if (!actions.hidden) {
      if (e.key === 'Escape') toggleActions()
      else if (['ArrowUp','ArrowDown'].includes(e.key)) {
        const scope = disk.hidden ? home : disk
        const next = e.target === rescan ? scope : rescan
        next.focus()
      } else return
      e.preventDefault()
      return
    }
    if (e.target.tagName === 'BUTTON' && (e.key === 'Enter' || e.key === ' ')) return
    if (e.target === filter) {
      if (e.isComposing) return
      if (e.key === 'Escape' && filter.value) {
        filter.value = ''
        filter.dispatchEvent(new Event('input'))
        e.preventDefault()
        return
      }
      if (!['Enter','Escape','ArrowUp','ArrowDown'].includes(e.key)) return
      if (e.key === 'Enter' || e.key === 'Escape') panel.focus({ preventScroll: true })
    }
    const command = { Enter: 1, Escape: 2, ArrowUp: 3, ArrowDown: 4 }[e.key]
    if (command) dispatch(command)
    else if (/^[1-5]$/.test(e.key)) switchTo(version, options[Number(e.key) - 1])
    else if (e.key.toLowerCase() === 'b' && !e.repeat) switchTo(1 - version)
    else if (e.key === ' ' && !e.repeat) pause(!paused)
    else if (e.key === 'ArrowRight') step()
    else return
    e.preventDefault()
  })
  document.addEventListener('visibilitychange', () => {
    last = null
    if (!document.hidden) request()
  })
  reset(params.has('loop') && !reduced.matches)
  if (initial) switchTo(0, initial)
}

start().catch(failed)