<!--
  Devices waiting to pair, each with its own PIN box. The PIN goes to the request you pick
  (GHSA-36ff-frg7-492f): with two requests waiting, typing a PIN can't approve the wrong one.
  Reads status.pending_pairings; the page keeps status fresh with pollStatus().
-->
<template>
  <div class="pairbox">
    <p v-if="!waiting.length" class="a-muted pair-idle">
      <span class="a-spinner" aria-hidden="true"></span>
      In Moonlight, add this PC. When it shows a PIN, the device appears here.
    </p>
    <form v-for="p in waiting" :key="p.id" class="pair-req" @submit.prevent="pair(p)" :aria-label="`Pair ${title(p)}`">
      <div class="pair-who">
        <strong>{{ title(p) }}</strong>
        <span class="a-faint a-mono">{{ p.address }}</span>
      </div>
      <div class="a-row pair-fields">
        <div class="a-field">
          <label :for="`pin-${p.id}`">PIN it shows</label>
          <input :id="`pin-${p.id}`" class="a-input pin" v-model="form(p).pin" inputmode="numeric" maxlength="4"
                 placeholder="0000" autocomplete="off" required pattern="\d{4}" :disabled="form(p).busy">
        </div>
        <div class="a-field" style="flex: 1 1 150px">
          <label :for="`name-${p.id}`">Name</label>
          <input :id="`name-${p.id}`" class="a-input" v-model="form(p).name" placeholder="Living room TV" :disabled="form(p).busy">
        </div>
        <button class="a-btn primary" :disabled="form(p).busy">{{ form(p).busy ? 'Pairing…' : 'Pair' }}</button>
        <button type="button" class="a-btn" :disabled="form(p).busy" @click="deny(p)">Not mine</button>
      </div>
    </form>
  </div>
</template>

<script>
import { api, status, refreshStatus } from './api.js'
import { toast, toastError, ask } from './ui.js'

const LEGACY = 'Legacy Moonlight Client'

export default {
  emits: ['paired'],
  props: {
    // What newly paired devices may do, for the success message.
    permLabel: { type: String, default: '' },
  },
  data() {
    return { status, forms: {} }
  },
  computed: {
    waiting() {
      return this.status.data?.pending_pairings || []
    },
  },
  methods: {
    title(p) {
      return !p.name || p.name === LEGACY ? 'A Moonlight device' : p.name
    },
    form(p) {
      if (!this.forms[p.id]) {
        this.forms[p.id] = { pin: '', name: p.name && p.name !== LEGACY ? p.name : '', busy: false }
      }
      return this.forms[p.id]
    },
    async pair(p) {
      const f = this.form(p)
      f.busy = true
      const name = f.name.trim()
      try {
        await api.post('./api/pin', { pairing_id: p.id, pin: f.pin.trim(), name })
        toast(`Paired ${name || this.title(p)}.${this.permLabel ? ` It can: ${this.permLabel}.` : ''}`)
        delete this.forms[p.id]
        this.$emit('paired')
      } catch (e) {
        toastError(new Error("Pairing didn't finish. Check the PIN is the one on that device's screen right now, and try again."))
        f.busy = false
      } finally {
        refreshStatus()
      }
    },
    async deny(p) {
      if (!await ask({ title: `Turn down ${this.title(p)}?`, body: `The pairing request from ${p.address} is dropped. Moonlight on that device shows that pairing failed.`, confirm: 'Turn down', danger: true })) return
      try {
        await api.del('./api/pin', { pairing_id: p.id })
        delete this.forms[p.id]
      } catch (e) {
        toastError(e)
      } finally {
        refreshStatus()
      }
    },
  },
}
</script>

<style scoped>
.pairbox { display: flex; flex-direction: column; gap: 12px; }
.pair-idle { margin: 0; display: flex; align-items: center; gap: 10px; }
.pair-req {
  border: 1px solid var(--accent); border-radius: 12px; padding: 12px 14px;
  background: color-mix(in srgb, var(--accent) 6%, transparent);
  display: flex; flex-direction: column; gap: 10px;
}
.pair-who { display: flex; align-items: baseline; gap: 10px; flex-wrap: wrap; }
.pair-fields { align-items: flex-end; }
</style>
