// Checks `apollo telegram` against the test instance, with a stand-in for Telegram on this PC:
// nothing is sent to the real service. Start the test instance with
// APOLLO_TELEGRAM_API=http://127.0.0.1:48299 set, then run this. It refuses if the instance already
// has a bot.
// Usage: node telegramclitest.mjs <path to apollo.exe> <path to the instance's sunshine.conf>
import http from 'node:http'
import { spawn } from 'node:child_process'

const [EXE, CONF] = process.argv.slice(2)
if (!EXE || !CONF) { console.log('usage: node telegramclitest.mjs <apollo.exe> <sunshine.conf>'); process.exit(2) }
const TOKEN = '123456789:' + 'FAKEtoken_for-tests'.padEnd(35, 'x')
const ME = 4242

let failures = 0
const check = (ok, what) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}`); if (!ok) failures++ }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

// --- stand-in for Telegram
const sent = []
let updates = [], nextUpdate = 1000
const server = http.createServer((req, res) => {
  let body = ''
  req.on('data', (d) => (body += d))
  req.on('end', async () => {
    const [, token, method] = req.url.match(/^\/bot([^/]+)\/(\w+)$/) || []
    const p = body ? JSON.parse(body) : {}
    const reply = (code, o) => { res.writeHead(code, { 'Content-Type': 'application/json' }); res.end(JSON.stringify(o)) }
    const ok = (result) => reply(200, { ok: true, result })
    if (token !== TOKEN) return reply(401, { ok: false, error_code: 401, description: 'Unauthorized' })
    if (method === 'getMe') return ok({ id: 1, is_bot: true, username: 'ApolloTestBot' })
    if (method === 'getWebhookInfo') return ok({ url: '' })
    if (method === 'sendMessage') { sent.push(p.text); return ok({ message_id: sent.length }) }
    if (method === 'getUpdates') {
      updates = updates.filter((u) => u.update_id >= (p.offset || 0))
      for (let i = 0; i < (p.timeout || 0) * 10 && !updates.length; i++) await sleep(100)
      return ok(updates)
    }
    reply(404, { ok: false, error_code: 404, description: 'Not Found' })
  })
})
await new Promise((r) => server.listen(48299, '127.0.0.1', r))

const outputs = []
const run = (args, input = '') => new Promise((resolve) => {
  const p = spawn(EXE, ['--config', CONF, ...args])
  let out = '', err = ''
  p.stdout.on('data', (d) => (out += d))
  p.stderr.on('data', (d) => (err += d))
  p.on('close', (code) => { outputs.push(out + err); resolve({ code, out, err }) })
  p.stdin.on('error', () => {})
  p.stdin.end(input)
})
const tg = (...args) => run(['telegram', ...args])
const state = async () => JSON.parse((await run(['--json', 'telegram'])).out)

if ((await state()).configured) { console.log('This instance already has a bot; not touching it.'); process.exit(2) }
let r = await tg()
check(r.code === 0 && /no bot yet/.test(r.out), 'says there is no bot yet')
r = await tg('token', TOKEN)
check(r.code === 1 && /off the command line/.test(r.err) && !(await state()).configured, 'a token on the command line is refused, and not used')
r = await tg('token')
check(r.code === 1 && /no token given/.test(r.err), 'an empty token is refused')
r = await run(['telegram', 'token'], 'nonsense\n')
check(r.code === 1 && /doesn't look like/.test(r.err), `a malformed token is refused (${r.err.trim()})`)
r = await tg('on')
check(r.code === 1 && /Link a chat first/.test(r.err), "it can't be switched on before a chat is linked")
r = await tg('link')
check(r.code === 1 && /Add a bot first/.test(r.err), "a chat can't be linked before there is a bot")

r = await run(['telegram', 'token'], `\uFEFF${TOKEN}\r\n`)
const code = r.out.match(/start=([0-9a-f]+)/i)?.[1]
check(r.code === 0 && /@ApolloTestBot/.test(r.out) && !!code, 'a piped token is accepted (with a byte order mark and CRLF), and shows how to link')
const link = async (c) => {
  updates.push({ update_id: nextUpdate++, message: { message_id: 1, chat: { id: ME, type: 'private', first_name: 'Tester' }, text: `/start ${c}` } })
  for (let i = 0; i < 50; i++) { const s = await state(); if (s.linked && !s.link) return s; await sleep(200) }
}
check((await link(code))?.enabled, 'pressing Start links the chat and switches it on')
r = await tg()
check(/Chat: {2}Tester/.test(r.out) && /State: on/.test(r.out), 'shows the chat, and that it is on')
r = await tg('test')
check(r.code === 0 && sent.some((t) => /^Test from/.test(t)), 'the test message arrived')
r = await tg('off')
check(r.code === 0 && !(await state()).enabled, 'off')
r = await tg('on')
check(r.code === 0 && (await state()).enabled, 'on')
r = await tg('link')
check(r.code === 0 && /start=/.test(r.out), 'a new link can be made to change chats')
r = await tg('nope')
check(r.code === 1 && /usage/.test(r.err), 'an unknown action shows the usage')
r = await tg('remove')
check(r.code === 0 && !(await state()).configured, 'remove forgets the bot')
check(!outputs.some((o) => o.includes(TOKEN.slice(10))), 'the token was never printed')

console.log(failures ? `\n${failures} check(s) failed` : '\nall checks passed')
process.exit(failures ? 1 : 0)
