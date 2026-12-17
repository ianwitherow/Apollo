/** Device permissions: the bits Apollo stores, and the presets the UI offers. */
export const P = {
  controller: 0x00000100,
  touch: 0x00000200,
  pen: 0x00000400,
  mouse: 0x00000800,
  keyboard: 0x00001000,
  clipboard_set: 0x00010000,
  clipboard_read: 0x00020000,
  server_cmd: 0x00100000,
  list: 0x01000000,
  view: 0x02000000,
  launch: 0x04000000,
}

export const ALL = 0x071F1F00
export const ALL_INPUT = 0x00001F00

export const PRESETS = [
  {
    id: 'full', label: 'Full', perm: ALL,
    summary: 'Everything, clipboard and server commands included',
    about: 'Everything: play, clipboard, server commands. The first device you pair gets this.',
  },
  {
    id: 'play', label: 'Play', perm: 0x07001F00,
    summary: 'Start apps, controller, mouse, keyboard, touch',
    about: 'List and start apps, watch, and use a controller, mouse, keyboard and touch.',
  },
  {
    id: 'view', label: 'View', perm: 0x03000000,
    summary: 'Watch only: no launching, no input',
    about: "Join a stream that's already running, with no input. Upstream Apollo's old default.",
  },
]

export function presetOf(perm) {
  const p = PRESETS.find((x) => x.perm === (perm & ALL))
  return p ? p.id : 'custom'
}

/** The switches shown for a custom device. `implied` = turned on by a stronger switch. */
export const GROUPS = [
  {
    name: 'Apps',
    items: [
      { key: 'list', label: 'See the app list', impliedBy: ['view', 'launch'] },
      { key: 'view', label: 'Watch a running stream', impliedBy: ['launch'] },
      { key: 'launch', label: 'Start and quit apps' },
    ],
  },
  {
    name: 'Input',
    items: [
      { key: 'controller', label: 'Controller' },
      { key: 'keyboard', label: 'Keyboard' },
      { key: 'mouse', label: 'Mouse' },
      { key: 'touch', label: 'Touch' },
      { key: 'pen', label: 'Pen' },
    ],
  },
  {
    name: 'Extras',
    items: [
      { key: 'clipboard_set', label: 'Paste into this PC' },
      { key: 'clipboard_read', label: 'Copy from this PC' },
      { key: 'server_cmd', label: 'Run server commands' },
    ],
  },
]

export const has = (perm, key) => (perm & P[key]) !== 0
export const implied = (perm, item) => (item.impliedBy || []).some((k) => has(perm, k))

export function summarize(perm) {
  const preset = PRESETS.find((x) => x.perm === (perm & ALL))
  if (preset) return preset.summary
  const parts = []
  if (has(perm, 'launch')) parts.push('start apps')
  else if (has(perm, 'view')) parts.push('watch only')
  else if (has(perm, 'list')) parts.push('see apps, not watch')
  else parts.push("can't watch")
  const inputs = ['controller', 'keyboard', 'mouse', 'touch', 'pen'].filter((k) => has(perm, k))
  if (inputs.length === 5) parts.push('all input')
  else if (inputs.length) parts.push(inputs.join(', '))
  else parts.push('no input')
  if (has(perm, 'clipboard_set') || has(perm, 'clipboard_read')) parts.push('clipboard')
  if (has(perm, 'server_cmd')) parts.push('server commands')
  const s = parts.join(' · ')
  return s.charAt(0).toUpperCase() + s.slice(1)
}

/** What's stopping this device from playing, or null. */
export function playProblem(perm) {
  if (!has(perm, 'launch')) return "can't start apps"
  if (!has(perm, 'controller')) return "can't use a controller"
  return null
}
