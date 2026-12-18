// Pairs simulated devices (device.mjs) with the fork's test instance and checks the
// GHSA-36ff fix: the PIN goes to the request picked by id, wrong PINs fail, requests can be
// turned down, retries from the same address replace their own request.
// Run against the side-by-side test instance only (test-run/sunshine.conf: pairing on 48289, web UI
// on 48290, web_ui_auth = lan); it pairs and then unpairs throwaway devices named "Pairtest ...".
// Usage: NODE_TLS_REJECT_UNAUTHORIZED=0 node pairtest.mjs
// Needs Node 22 and OpenSSL (OPENSSL below, or set OPENSSL in the environment).
import crypto from 'node:crypto'
import https from 'node:https'
import fs from 'node:fs'
import path from 'node:path'
import { execFileSync } from 'node:child_process'
import { HTTP_PORT, OPENSSL, dir, finishPairing, hex, makeClient, pairGet, startPairing, statusCode, tag } from './device.mjs'

const HTTPS_PORT = HTTP_PORT - 5
const WEB = 'https://127.0.0.1:48290'

let failures = 0
const check = (ok, what) => { console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}`); if (!ok) failures++ }

async function web(method, p, body) {
  const r = await fetch(WEB + p, { method, headers: body ? { 'Content-Type': 'application/json' } : {}, body: body ? JSON.stringify(body) : undefined })
  return { code: r.status, json: await r.json().catch(() => ({})) }
}
const waiting = async () => (await web('GET', '/api/pin')).json.pairings || []
const sleep = (ms) => new Promise((r) => setTimeout(r, ms))
const clientNames = async () => ((await web('GET', '/api/clients/list')).json.named_certs || []).map((c) => c.name)

const A = makeClient('a'), B = makeClient('b'), C = makeClient('c')

// 0. Nothing waiting; PIN without an id is refused.
check((await waiting()).length === 0, 'no pairing requests at start')
const noId = await web('POST', '/api/pin', { pin: '1234', name: 'x' })
check(noId.code === 400, `POST /api/pin without pairing_id is refused (HTTP ${noId.code}: ${noId.json.error})`)

// 1. Two devices ask at once. The PIN goes to the one picked, not the other.
const a = startPairing(A, 'UNIQ-A', 'roth')
const b = startPairing(B, 'UNIQ-B', 'Living room TV')
await sleep(500)
let list = await waiting()
check(list.length === 2, `both requests listed: ${JSON.stringify(list.map((p) => [p.name, p.address]))}`)
const status = (await web('GET', '/api/status')).json
check((status.pending_pairings || []).length === 2, '/api/status carries pending_pairings')
const bReq = list.find((p) => p.name === 'Living room TV')
const pinPost = web('POST', '/api/pin', { pairing_id: bReq.id, pin: '4321', name: 'Pairtest B' })
const bAnswer = await b.pending
check(statusCode(bAnswer) === 200 && !!tag(bAnswer, 'plaincert'), 'B got the server certificate after its PIN')
const bResult = await finishPairing(B, 'UNIQ-B', b.salt, '4321')
check(bResult.paired, `B finished pairing (${bResult.step})`)
const bPost = await pinPost
check(bPost.code === 200 && bPost.json.status === true, `POST /api/pin reported success for B (${JSON.stringify(bPost.json)})`)
list = await waiting()
check(list.length === 1 && list[0].name === 'Legacy Moonlight Client', 'A is still waiting, untouched')
check((await clientNames()).includes('Pairtest B'), 'B is in the paired list under the name given')

// 1b. GHSA-6jvv: only the exact paired certificate is accepted. A certificate signed with B's key
// (which a paired device could mint for itself) must not pass as B.
function httpsGet(key, cert, p) {
  return new Promise((resolve) => {
    const req = https.get({ host: '127.0.0.1', port: HTTPS_PORT, path: p, key, cert, rejectUnauthorized: false, agent: false, timeout: 10000 }, (res) => {
      let body = ''
      res.on('data', (d) => (body += d))
      res.on('end', () => resolve({ code: res.statusCode, body }))
    })
    req.on('error', (e) => resolve({ error: e.code || e.message }))
  })
}
const bKey = path.join(dir, 'b.key'), bCrt = path.join(dir, 'b.crt')
const dKey = path.join(dir, 'derived.key'), dCsr = path.join(dir, 'derived.csr'), dCrt = path.join(dir, 'derived.crt')
execFileSync(OPENSSL, ['req', '-new', '-newkey', 'rsa:2048', '-nodes', '-keyout', dKey, '-out', dCsr, '-subj', '/CN=pairtest-b'], { stdio: 'ignore' })
execFileSync(OPENSSL, ['x509', '-req', '-in', dCsr, '-CA', bCrt, '-CAkey', bKey, '-CAcreateserial', '-out', dCrt, '-days', '30', '-sha256'], { stdio: 'ignore' })
const real = await httpsGet(B.key, B.pem, '/applist?uniqueid=UNIQ-B')
check(real.code === 200 && /<App>/.test(real.body), `B's own certificate is accepted on the encrypted port (${real.code ?? real.error})`)
const derived = await httpsGet(fs.readFileSync(dKey, 'utf8'), fs.readFileSync(dCrt, 'utf8'), '/applist?uniqueid=UNIQ-B')
check(!(derived.code === 200 && /<App>/.test(derived.body)), `a certificate signed by B's key is refused (${derived.code ? 'HTTP ' + derived.code : derived.error})`)

// 2. Wrong PIN: A's device shows 1111, the operator types 2222.
const aReq = list[0]
const aPost = web('POST', '/api/pin', { pairing_id: aReq.id, pin: '2222', name: 'Pairtest A' })
await a.pending
const aResult = await finishPairing(A, 'UNIQ-A', a.salt, '1111')
check(!aResult.paired, `wrong PIN: A not paired (${aResult.step})`)
const aPostR = await aPost
check(aPostR.json.status === false || aPostR.code !== 200, `POST /api/pin reported failure for the wrong PIN (${aPostR.code} ${JSON.stringify(aPostR.json)})`)
check(!(await clientNames()).includes('Pairtest A'), 'A is not in the paired list')
check((await waiting()).length === 0, 'nothing left waiting after the failed attempt')

// 3. Turn a request down.
const c = startPairing(C, 'UNIQ-C', 'Stranger')
await sleep(300)
const cReq = (await waiting())[0]
const del = await web('DELETE', '/api/pin', { pairing_id: cReq.id })
check(del.json.status === true, 'DELETE /api/pin turned the request down')
const cAnswer = await c.pending
check(tag(cAnswer, 'paired') === '0', `the device was told pairing failed (status ${statusCode(cAnswer)})`)

// 4. Retry from the same device (same fixed unique ID, same address) replaces its own request.
const r1 = startPairing(C, '0123456789ABCDEF', 'roth')
await sleep(300)
const r2 = startPairing(C, '0123456789ABCDEF', 'roth')
const r1Answer = await r1.pending
check(tag(r1Answer, 'paired') === '0', 'the first attempt was answered "replaced"')
await sleep(300)
list = await waiting()
check(list.length === 1, 'only the retry is waiting')
await web('DELETE', '/api/pin', { pairing_id: list[0].id })
await r2.pending

// 5. Passphrase (OTP) pairing: no PIN typed on the PC; the device proves it knows the passphrase.
async function otpPair(client, uniqueid, passphrase, usePassphrase, deviceName = 'Pairtest OTP') {
  const otp = (await web('POST', '/api/otp', { passphrase, deviceName })).json.otp
  const salt = crypto.randomBytes(16)
  const otpauth = crypto.createHash('sha256').update(otp + hex(salt) + usePassphrase).digest('hex').toUpperCase()
  const first = await pairGet({ uniqueid, devicename: 'roth', updateState: 1, phrase: 'getservercert', salt: hex(salt), clientcert: hex(Buffer.from(client.pem)), otpauth })
  check(!!tag(first, 'plaincert'), `passphrase pairing answers at once (${usePassphrase === passphrase ? 'right' : 'wrong'} passphrase)`)
  return finishPairing(client, uniqueid, salt, otp)
}
const good = await otpPair(A, 'UNIQ-OTP1', 'testphrase', 'testphrase')
check(good.paired && (await clientNames()).includes('Pairtest OTP'), 'right passphrase: paired under the name given')
const bad = await otpPair(B, 'UNIQ-OTP2', 'testphrase', 'nottheone')
check(!bad.paired, `wrong passphrase: not paired (${bad.step})`)
check((await waiting()).length === 0, 'passphrase attempts never show up as waiting for a PIN')

// 6. The same device pairing again (same certificate) updates its one record: the new name, but the
// UUID and the permissions granted before are kept, and no duplicate appears.
const clientList = async () => (await web('GET', '/api/clients/list')).json.named_certs || []
const before = (await clientList()).find((c) => c.name === 'Pairtest OTP')
const PERM_TEST = 0x00000300 // two input bits, unlike the default for new devices
if (before) await web('POST', '/api/clients/update', { uuid: before.uuid, name: before.name, perm: PERM_TEST })
const again = await otpPair(A, 'UNIQ-OTP1', 'testphrase', 'testphrase', 'Pairtest OTP renamed')
const after = (await clientList()).filter((c) => c.name.startsWith('Pairtest OTP'))
check(again.paired, `the same device can pair again (${again.step})`)
check(after.length === 1 && after[0].name === 'Pairtest OTP renamed', `re-pairing left one record, renamed: ${JSON.stringify(after.map((c) => c.name))}`)
check(!!before && after[0]?.uuid === before.uuid, 're-pairing kept the device\'s UUID')
check(after[0]?.perm === PERM_TEST, `re-pairing kept the permissions granted before (0x${(after[0]?.perm ?? 0).toString(16)})`)

// Clean up the paired test device.
const clients = (await web('GET', '/api/clients/list')).json.named_certs || []
for (const cl of clients.filter((x) => x.name.startsWith('Pairtest'))) await web('POST', '/api/clients/unpair', { uuid: cl.uuid })
check(!(await clientNames()).some((n) => n.startsWith('Pairtest')), 'test devices removed')

console.log(failures ? `\n${failures} check(s) failed` : '\nall checks passed')
process.exit(failures ? 1 : 0)
