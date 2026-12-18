// Checks pairing over Telegram end to end, with a stand-in for Telegram on this PC: nothing is sent
// to the real service. Start the test instance with APOLLO_TELEGRAM_API=http://127.0.0.1:48299 set,
// then run this. It refuses if the instance already has a bot.
// Usage: NODE_TLS_REJECT_UNAUTHORIZED=0 node telegramtest.mjs [path to the instance's log]
import http from 'node:http'
import fs from 'node:fs'
import { finishPairing, makeClient, startPairing, tag } from './device.mjs'

const WEB = 'https://127.0.0.1:48290'
const LOG = process.argv[2]
const TOKEN = '123456789:' + 'FAKEtoken_for-tests'.padEnd(35, 'x')
const ME = 4242, STRANGER = 666

let failures = 0
const check = (ok, what) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}`); if (!ok) failures++ }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

// --- stand-in for Telegram
const sent = []
let updates = [], nextUpdate = 1000, nextMessage = 1, webhook = '', conflict = false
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
    if (method === 'getWebhookInfo') return ok({ url: webhook })
    if (method === 'sendMessage') {
      const m = { message_id: nextMessage++, chat_id: p.chat_id, text: p.text, force: !!p.reply_markup?.force_reply }
      sent.push(m)
      return ok({ message_id: m.message_id })
    }
    if (method === 'getUpdates') {
      if (conflict) return reply(409, { ok: false, error_code: 409, description: 'Conflict: terminated by other getUpdates request' })
      updates = updates.filter((u) => u.update_id >= (p.offset || 0))
      for (let i = 0; i < (p.timeout || 0) * 10 && !updates.length; i++) await sleep(100)
      return ok(updates)
    }
    reply(404, { ok: false, error_code: 404, description: 'Not Found' })
  })
})
await new Promise((r) => server.listen(48299, '127.0.0.1', r))
const say = (chat, text, replyTo) => updates.push({
  update_id: nextUpdate++,
  message: { message_id: nextMessage++, chat: { id: chat, type: 'private', first_name: chat === ME ? 'Tester' : 'Stranger' }, text, ...(replyTo ? { reply_to_message: { message_id: replyTo } } : {}) },
})
async function until(find, ms = 15000) {
  const end = Date.now() + ms
  for (;;) {
    const r = await find()
    if (r || Date.now() > end) return r
    await sleep(100)
  }
}
const message = (re, after = 0) => until(() => sent.slice(after).find((m) => re.test(m.text)))

async function web(method, p, body) {
  const r = await fetch(WEB + p, { method, headers: body ? { 'Content-Type': 'application/json' } : {}, body: body ? JSON.stringify(body) : undefined })
  const text = await r.text()
  let json = {}
  try { json = JSON.parse(text) } catch { /* not JSON */ }
  return { code: r.status, json, text }
}
const tg = (action, extra) => web('POST', '/api/telegram', { action, ...extra })
const list = async () => (await web('GET', '/api/clients/list')).json.named_certs || []
const unpairTests = async () => { for (const c of (await list()).filter((x) => x.name.startsWith('Tgtest'))) await web('POST', '/api/clients/unpair', { uuid: c.uuid }) }

const before = (await web('GET', '/api/telegram')).json
if (before.configured) { console.log('This instance already has a bot; not touching it.'); process.exit(2) }
await unpairTests()

// 1. Adding a bot
check(before.status === true && before.enabled === false, 'off until it is set up')
check((await tg('token', { token: 'nonsense' })).code === 400, 'a malformed token is refused')
const unknown = await tg('token', { token: TOKEN.replace('FAKE', 'NOPE') })
check(unknown.code === 400 && /doesn't know/.test(unknown.json.error), `an unknown token is refused (${unknown.json.error})`)
webhook = 'https://example.com/hook'
const hooked = await tg('token', { token: TOKEN })
check(hooked.code === 400 && /already uses/.test(hooked.json.error), 'a bot something else uses is refused')
webhook = ''
say(STRANGER, '/start') // before setup: an old message waiting in the bot's queue
const added = await tg('token', { token: TOKEN })
check(added.json.configured && added.json.bot === 'ApolloTestBot' && !added.json.linked, 'the bot was added, no chat yet')
const code = new URL(added.json.link.url).searchParams.get('start')

// 2. Linking needs the code
say(STRANGER, '/start 000000000000000000000000')
await sleep(1500)
check(!(await web('GET', '/api/telegram')).json.linked, "a chat without the right code isn't linked")
say(ME, `/start ${code}`)
check(!!(await until(async () => (await web('GET', '/api/telegram')).json.linked)), 'the chat that sent the code is linked')
const linked = (await web('GET', '/api/telegram')).json
check(linked.enabled && linked.chat === 'Tester' && !linked.link, 'linking switched it on and used up the code')
check(!!(await message(/^Linked to/)), 'the chat was told')
await tg('test')
check(!!(await message(/^Test from/)), 'the test message arrived')
for (const p of ['/api/telegram', '/api/config', '/api/status']) check(!(await web('GET', p)).text.includes(TOKEN.slice(10)), `${p} doesn't contain the token`)

const A = makeClient('a'), B = makeClient('b'), C = makeClient('c')
async function ask(client, id, name) {
  const n = sent.length
  const p = startPairing(client, id, name)
  return { ...p, id, client, message: await message(/wants to pair/, n) }
}

// 3. The usual case, twice: the first device ever paired always gets Full, so the second one shows
// what new devices get.
let n = sent.length
let a = await ask(A, 'TG-A', 'Living room TV')
check(!!a.message && a.message.chat_id === ME && a.message.force, `the request was sent: ${JSON.stringify(a.message?.text)}`)
check(/https:\/\/127\.0\.0\.1:48290\/pin/.test(a.message?.text), 'with a link to the Devices page')
say(STRANGER, '4394 Tgtest Stranger')
await sleep(1500)
check((await web('GET', '/api/pin')).json.pairings.length === 1, "another chat's PIN is ignored")
say(ME, 'hello?')
check(!!(await message(/I need the 4 digits/, n)), 'an unclear answer gets help')
say(ME, '4394 Tgtest A')
await a.pending
check((await finishPairing(A, 'TG-A', a.salt, '4394')).paired, 'the device paired with the PIN from the chat')
check(!!(await message(/^Paired Tgtest A with .*Access: Full\.$/, n)), 'the chat was told it paired, with Full access')
let b = await ask(B, 'TG-B', 'roth')
check(/^A Moonlight device \(127/.test(b.message.text), 'a nameless device is described plainly')
say(ME, '0007 Tgtest B', b.message.message_id)
await b.pending
check((await finishPairing(B, 'TG-B', b.salt, '0007')).paired, 'a second device paired, with a PIN starting in 0')
check((await list()).find((c) => c.name === 'Tgtest B')?.perm === 0x071F1F00, 'and has Full access, as new devices do by default')

// 4. Pairing again keeps the device's access
n = sent.length
b = await ask(B, 'TG-B', 'roth')
say(ME, '1234 Tgtest B')
await b.pending
await finishPairing(B, 'TG-B', b.salt, '1234')
check(!!(await message(/keeps the access it had/, n)), 'pairing the same device again says it keeps its access')

// 5. Wrong PIN
n = sent.length
let c = await ask(C, 'TG-C', 'Tablet')
say(ME, '2222 Tgtest C')
await c.pending
check(!(await finishPairing(C, 'TG-C', c.salt, '1111')).paired, 'a wrong PIN does not pair')
check(!!(await message(/^Pairing didn't work/, n)), 'the chat was told it failed')

// 6. Two at once: which one must be clear. One is turned down, the other handled in Apollo.
n = sent.length
c = await ask(C, 'TG-C', 'Tablet')
const d = await ask(A, 'TG-D', 'Phone')
say(ME, '5555')
check(!!(await message(/More than one device/, n)), 'with two waiting, a bare PIN is not guessed at')
check((await web('GET', '/api/pin')).json.pairings.length === 2, 'both are still waiting')
say(ME, 'no', c.message.message_id)
check(tag(await c.pending, 'paired') === '0' && !!(await message(/^Turned down Tablet/, n)), '"no" to the first message turned down that device')
const left = (await web('GET', '/api/pin')).json.pairings
check(left.length === 1 && left[0].name === 'Phone', 'the other one is untouched')
await web('DELETE', '/api/pin', { pairing_id: left[0].id })
await d.pending
check(!!(await message(/^Phone .* no longer waiting/, n)), 'handled in Apollo: the chat was told')

// 7. Someone else reading the bot's messages is reported, and recovers
conflict = true
const e = await ask(C, 'TG-E', 'Tablet')
check(!!(await until(async () => /Another program/.test((await web('GET', '/api/telegram')).json.error))), 'a second reader of the bot is reported')
conflict = false
check(!!(await until(async () => !(await web('GET', '/api/telegram')).json.error, 20000)), 'and the report clears once it stops')
say(ME, 'no')
await e.pending

// 8. Flooding: at most 10 requests in 10 minutes reach the chat (7 were sent above)
const floods = []
for (let i = 0; i < 6; i++) {
  floods.push(startPairing(C, `TG-F${i}`, `Flood ${i}`))
  await sleep(300)
}
await sleep(6000)
const total = sent.filter((m) => /wants to pair with/.test(m.text)).length
check(total === 10, `a flood of requests stops at 10 messages (${total})`)
for (const p of (await web('GET', '/api/pin')).json.pairings) await web('DELETE', '/api/pin', { pairing_id: p.id })
await Promise.all(floods.map((f) => f.pending))

// 9. Off means off; removing forgets the token
const off = await tg('disable')
check(off.json.enabled === false, 'it can be switched off')
await tg('enable')
const gone = await tg('forget')
check(!gone.json.configured && !gone.json.linked, 'removing the bot forgets it')

await unpairTests()
check(!(await list()).some((x) => x.name.startsWith('Tgtest')), 'test devices removed')
if (LOG) check(!fs.readFileSync(LOG, 'utf8').includes(TOKEN.slice(10)), "the token isn't in the log")
console.log(failures ? `\n${failures} check(s) failed` : '\nall checks passed')
process.exit(failures ? 1 : 0)
