import { reactive } from 'vue'

/**
 * JSON calls to Apollo's web API. Throws an Error with the server's message on failure;
 * if the session has expired, goes to the login page instead.
 */
async function request(method, path, body) {
  const opts = { method, credentials: 'include', headers: {} }
  if (method !== 'GET') {
    opts.headers['Content-Type'] = 'application/json'
    opts.body = JSON.stringify(body ?? {})
  }
  let r
  try {
    r = await fetch(path, opts)
  } catch (e) {
    throw new Error("Can't reach Apollo. Is it running?")
  }
  if (r.redirected) {
    const to = new URL(r.url)
    if (/\/(login|welcome)\/?$/.test(to.pathname)) {
      location.href = r.url
      throw new Error('Sign in needed')
    }
  }
  const text = await r.text()
  let data = {}
  if (text) {
    try {
      data = JSON.parse(text)
    } catch (e) {
      throw new Error(`Apollo sent something unexpected for ${path} (HTTP ${r.status})`)
    }
  }
  if (!r.ok || data.status === false) {
    throw new Error(data.error || data.message || `${path} failed (HTTP ${r.status})`)
  }
  return data
}

export const api = {
  get: (path) => request('GET', path),
  post: (path, body) => request('POST', path, body),
  del: (path, body) => request('DELETE', path, body),
  text: async (path) => {
    const r = await fetch(path, { credentials: 'include' })
    if (!r.ok) throw new Error(`${path} failed (HTTP ${r.status})`)
    return r.text()
  },
}

/** Shared /api/status, so the sidebar and the page don't each fetch it. */
export const status = reactive({ data: null, error: null, at: 0 })
let inflight = null
export function refreshStatus() {
  if (inflight) return inflight
  inflight = api.get('./api/status')
    .then((d) => { status.data = d; status.error = null; status.at = Date.now() })
    .catch((e) => { status.error = e.message })
    .finally(() => { inflight = null })
  return inflight
}

/** Re-fetch status every `ms` while the tab is visible. Returns a stop function. */
export function pollStatus(ms = 3000) {
  refreshStatus()
  const id = setInterval(() => {
    if (document.visibilityState === 'visible') refreshStatus()
  }, ms)
  return () => clearInterval(id)
}

export function formatTime(epochSeconds) {
  const d = new Date(epochSeconds * 1000)
  const today = new Date()
  const time = d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
  if (d.toDateString() === today.toDateString()) return time
  const y = new Date(today)
  y.setDate(today.getDate() - 1)
  if (d.toDateString() === y.toDateString()) return `Yesterday ${time}`
  return `${d.toLocaleDateString([], { month: 'short', day: 'numeric' })} ${time}`
}

export function isLocalHost() {
  return ['localhost', '127.0.0.1', '[::1]'].includes(location.hostname)
}

/**
 * Ask Apollo to restart, wait until it answers again, then reload the page.
 * The restart drops the connection, so a failed request here is expected.
 */
export async function restartAndReload() {
  try { await fetch('./api/restart', { method: 'POST', credentials: 'include', headers: { 'Content-Type': 'application/json' }, body: '{}' }) } catch (e) { /* expected */ }
  await new Promise((r) => setTimeout(r, 2500))
  for (let i = 0; i < 90; i++) {
    try {
      const r = await fetch('./api/configLocale', { cache: 'no-store' })
      if (r.ok) { location.reload(); return }
    } catch (e) { /* still down */ }
    await new Promise((r) => setTimeout(r, 1000))
  }
  location.reload()
}
