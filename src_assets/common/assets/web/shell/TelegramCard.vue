<!--
  Pairing requests on Telegram: set up a bot, link a chat, switch it off again.
  The bot's token is only ever sent to Apollo, never shown again.
-->
<template>
  <details class="a-more" :open="open" @toggle="open = $event.target.open" v-if="t">
    <summary>Get pairing requests on Telegram<span class="a-faint"> · {{ summary }}</span></summary>
    <div class="a-card" style="margin-top: 10px">
      <p class="a-muted" style="margin: 0">
        When a device wants to pair, a bot messages you. Reply with the PIN on the device's screen and it's paired.
      </p>

      <form v-if="!t.configured" class="tg-col" @submit.prevent="run('token', { token }, 'Bot added')">
        <ol class="tg-steps a-muted">
          <li>In Telegram, message <a href="https://t.me/BotFather" target="_blank" rel="noopener">@BotFather</a> and send <span class="a-mono">/newbot</span>. Use a new bot for each PC.</li>
          <li>Paste the token it gives you here.</li>
        </ol>
        <div class="a-row" style="align-items: flex-end">
          <div class="a-field" style="flex: 1 1 260px; max-width: 460px">
            <label for="tg-token">Bot token</label>
            <input id="tg-token" class="a-input mono" type="password" v-model="token" required autocomplete="off" spellcheck="false" placeholder="123456789:AAE…">
          </div>
          <button class="a-btn primary" :disabled="busy">{{ busy ? 'Checking…' : 'Add the bot' }}</button>
        </div>
      </form>

      <template v-else>
        <div v-if="t.link" class="a-row" style="align-items: flex-start; gap: 24px">
          <div ref="qr" class="tg-qr" aria-hidden="true"></div>
          <div class="tg-col" style="flex: 1 1 260px">
            <div style="font-weight: 600">Link your chat</div>
            <div class="a-muted">Scan the code with your phone, or open <a :href="t.link.url" target="_blank" rel="noopener">@{{ t.bot }}</a>, then press Start.</div>
            <div class="a-faint">No Start button? Send it <span class="a-mono">{{ t.link.message }}</span></div>
            <div class="a-faint tg-wait"><span class="a-spinner" aria-hidden="true"></span> Waiting for you in Telegram…</div>
          </div>
        </div>

        <label v-if="t.linked" class="a-check">
          <input type="checkbox" :checked="t.enabled" :disabled="busy" @change="run($event.target.checked ? 'enable' : 'disable')">
          <span>Send pairing requests to {{ t.chat }}
            <span class="a-help">Through @{{ t.bot }}. Only replies from that chat count.</span></span>
        </label>
        <p v-else-if="!t.link" class="a-muted" style="margin: 0">@{{ t.bot }} is ready, but no chat is linked yet.</p>

        <div v-if="t.error" class="a-alert" role="status">{{ t.error }}</div>

        <div class="a-row">
          <button v-if="t.linked" type="button" class="a-btn small" :disabled="busy" @click="run('test', {}, 'Sent. Check Telegram.')">Send a test</button>
          <button v-if="!t.link" type="button" class="a-btn small" :disabled="busy" @click="run('link')">{{ t.linked ? 'Use another chat' : 'Link a chat' }}</button>
          <button type="button" class="a-btn small ghost-danger" :disabled="busy" @click="forget">Remove the bot</button>
        </div>
      </template>
    </div>
  </details>
</template>

<script>
import { api } from './api.js'
import { toast, toastError, ask } from './ui.js'

export default {
  data() {
    return { t: null, token: '', open: location.hash === '#telegram', busy: false, drawn: '' }
  },
  computed: {
    summary() {
      if (!this.t.configured) return 'off'
      if (this.t.error) return 'needs attention'
      if (this.t.linked) return this.t.enabled ? `on, to ${this.t.chat}` : 'off'
      return 'no chat linked'
    },
  },
  created() {
    this.load()
    this.timer = setInterval(() => {
      if (document.visibilityState === 'visible' && this.open && !this.busy) this.load()
    }, 2500)
  },
  beforeUnmount() { clearInterval(this.timer) },
  methods: {
    show(t) {
      const wasLinking = this.t?.link && !this.t.linked
      this.t = t
      if (wasLinking && t.linked) toast(`Linked to ${t.chat}`)
      this.$nextTick(this.draw)
    },
    draw() {
      const box = this.$refs.qr
      const url = this.t?.link?.url
      if (!box || !url || !window.QRCode) { this.drawn = ''; return }
      if (this.drawn === url && box.childElementCount) return
      this.drawn = url
      box.innerHTML = ''
      new window.QRCode(box, { text: url, width: 140, height: 140 })
    },
    async load() {
      try { this.show(await api.get('./api/telegram')) } catch (e) { /* the page's other calls report it */ }
    },
    async run(action, extra = {}, done = '') {
      this.busy = true
      try {
        this.show(await api.post('./api/telegram', { action, ...extra }))
        this.token = ''
        if (done) toast(done)
      } catch (e) {
        toastError(e)
        this.load()
      } finally {
        this.busy = false
      }
    },
    async forget() {
      if (!await ask({ title: 'Remove the bot?', body: 'Apollo deletes its token and stops sending pairing requests to Telegram.', confirm: 'Remove', danger: true })) return
      this.run('forget', {}, 'Removed the bot')
    },
  },
}
</script>

<style scoped>
.tg-col { display: flex; flex-direction: column; gap: 10px; }
.tg-steps { margin: 0; padding-left: 20px; display: flex; flex-direction: column; gap: 4px; }
.tg-wait { display: flex; align-items: center; gap: 10px; }
.tg-qr { padding: 8px; background: #fff; border-radius: 8px; min-width: 156px; min-height: 156px; }
</style>
