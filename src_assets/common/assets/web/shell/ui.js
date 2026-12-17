import { reactive } from 'vue'

/** Toasts and confirm dialogs, in place of alert() and confirm(). */
export const ui = reactive({
  toasts: [],
  dialog: null, // { title, body, confirm, cancel, danger, resolve }
})

let nextId = 1

export function toast(text, kind = 'ok', ms = 4500) {
  const id = nextId++
  ui.toasts.push({ id, text, kind })
  if (ms) setTimeout(() => dismiss(id), ms)
  return id
}

export function toastError(e) {
  return toast(e?.message || String(e), 'bad', 8000)
}

export function dismiss(id) {
  const i = ui.toasts.findIndex((t) => t.id === id)
  if (i >= 0) ui.toasts.splice(i, 1)
}

/** Resolves true if the person confirms. */
export function ask({ title, body = '', confirm = 'OK', cancel = 'Cancel', danger = false }) {
  return new Promise((resolve) => {
    ui.dialog = { title, body, confirm, cancel, danger, resolve }
  })
}
