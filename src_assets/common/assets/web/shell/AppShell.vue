<template>
  <div class="a-shell">
    <nav class="a-nav" aria-label="Main">
      <a class="a-brand" href="./">
        <svg width="28" height="28" viewBox="0 0 28 28" aria-hidden="true">
          <circle cx="14" cy="14" r="12" fill="none" stroke="#5EEAD4" stroke-width="2" />
          <path d="M9 18 L14 8 L19 18" fill="none" stroke="#5EEAD4" stroke-width="2" stroke-linejoin="round" />
        </svg>
        <div>
          <div class="a-brand-name">Apollo</div>
          <div class="a-brand-host">{{ status.data?.name || '\u00a0' }}</div>
        </div>
      </a>
      <div class="a-nav-links">
        <a v-for="l in links" :key="l.id" :href="l.href" :aria-current="l.id === page ? 'page' : null">{{ l.label }}</a>
      </div>
      <div class="a-nav-foot">
        <div v-if="authLine">{{ authLine }} · <a href="./password">change</a></div>
        <div class="a-version" v-if="status.data">Version {{ status.data.version }}</div>
      </div>
    </nav>

    <main class="a-main" :id="mainId">
      <slot></slot>
    </main>

    <div class="a-toasts" role="status" aria-live="polite">
      <div v-for="t in ui.toasts" :key="t.id" class="a-toast" :class="t.kind">
        <span>{{ t.text }}</span>
        <button type="button" @click="dismiss(t.id)" aria-label="Dismiss">✕</button>
      </div>
    </div>

    <dialog ref="dialog" class="a-dialog" @close="onDialogClose" @cancel.prevent="answer(false)">
      <template v-if="ui.dialog">
        <h2 class="a-h2">{{ ui.dialog.title }}</h2>
        <p v-if="ui.dialog.body">{{ ui.dialog.body }}</p>
        <div class="a-row">
          <button type="button" class="a-btn" @click="answer(false)">{{ ui.dialog.cancel }}</button>
          <button type="button" class="a-btn" :class="ui.dialog.danger ? 'danger' : 'primary'" @click="answer(true)" ref="confirmBtn">{{ ui.dialog.confirm }}</button>
        </div>
      </template>
    </dialog>
  </div>
</template>

<script>
import './fork.css'
import { status, refreshStatus } from './api.js'
import { ui, dismiss } from './ui.js'

export default {
  props: {
    page: { type: String, required: true },
    mainId: { type: String, default: 'content' },
  },
  data() {
    return {
      status,
      ui,
      links: [
        { id: 'overview', label: 'Overview', href: './' },
        { id: 'devices', label: 'Devices', href: './pin' },
        { id: 'apps', label: 'Apps', href: './apps' },
        { id: 'settings', label: 'Settings', href: './config' },
        { id: 'logs', label: 'Logs', href: './troubleshooting' },
      ],
    }
  },
  computed: {
    authLine() {
      const d = status.data
      if (!d) return ''
      if (d.auth_mode === 'lan') {
        return d.logged_in_without_password ? 'No password on this PC or your network' : 'Signed in'
      }
      return 'Password required'
    },
  },
  watch: {
    'ui.dialog'(d) {
      const el = this.$refs.dialog
      if (!el) return
      if (d && !el.open) {
        el.showModal()
        this.$nextTick(() => this.$refs.confirmBtn?.focus())
      } else if (!d && el.open) {
        el.close()
      }
    },
  },
  created() {
    document.documentElement.setAttribute('data-bs-theme', 'dark')
    if (!status.data) refreshStatus()
  },
  methods: {
    dismiss,
    answer(yes) {
      const d = ui.dialog
      ui.dialog = null
      d?.resolve(yes)
    },
    onDialogClose() {
      if (ui.dialog) this.answer(false)
    },
  },
}
</script>
