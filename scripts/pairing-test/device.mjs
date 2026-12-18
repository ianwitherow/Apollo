// Plays Moonlight's side of GameStream pairing against the test instance. Used by pairtest.mjs and
// telegramtest.mjs. Needs OpenSSL (OPENSSL below, or set OPENSSL in the environment).
import crypto from 'node:crypto'
import http from 'node:http'
import fs from 'node:fs'
import path from 'node:path'
import { execFileSync } from 'node:child_process'
import { fileURLToPath } from 'node:url'

export const HTTP_PORT = 48289
export const OPENSSL = process.env.OPENSSL || 'D:/msys64/ucrt64/bin/openssl.exe'
export const dir = path.dirname(fileURLToPath(import.meta.url))

export function makeClient(tag) {
  const key = path.join(dir, `${tag}.key`), crt = path.join(dir, `${tag}.crt`)
  execFileSync(OPENSSL, ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', key, '-out', crt,
    '-days', '30', '-subj', `/CN=pairtest-${tag}`, '-sha256'], { stdio: 'ignore' })
  const pem = fs.readFileSync(crt, 'utf8')
  return { pem, key: fs.readFileSync(key, 'utf8'), sig: certSignature(new crypto.X509Certificate(pem).raw) }
}

// The signatureValue BIT STRING of a DER certificate (what X509_get0_signature returns).
function certSignature(der) {
  let i = 0
  const readLen = () => {
    let len = der[i++]
    if (len & 0x80) { const n = len & 0x7f; len = 0; for (let k = 0; k < n; k++) len = (len << 8) | der[i++] }
    return len
  }
  i++; readLen() // outer SEQUENCE
  for (let skip = 0; skip < 2; skip++) { i++; const l = readLen(); i += l } // tbsCertificate, signatureAlgorithm
  if (der[i++] !== 0x03) throw new Error('no BIT STRING')
  const l = readLen()
  return der.subarray(i + 1, i + l) // drop the unused-bits byte
}

export const hex = (b) => Buffer.from(b).toString('hex').toUpperCase()
const sha256 = (...parts) => crypto.createHash('sha256').update(Buffer.concat(parts.map((p) => Buffer.from(p)))).digest()
function ecb(key, data, enc) {
  const c = (enc ? crypto.createCipheriv : crypto.createDecipheriv)('aes-128-ecb', key, null)
  c.setAutoPadding(false)
  return Buffer.concat([c.update(data), c.final()])
}

export function pairGet(params) {
  const qs = new URLSearchParams(params).toString()
  return new Promise((resolve, reject) => {
    const req = http.get({ host: '127.0.0.1', port: HTTP_PORT, path: `/pair?${qs}`, timeout: 120000, agent: false }, (res) => {
      let body = ''
      res.on('data', (d) => (body += d))
      res.on('end', () => resolve(body))
    })
    req.on('error', reject)
  })
}
export const tag = (xml, t) => (xml.match(new RegExp(`<${t}>([^<]*)</${t}>`)) || [])[1]
export const statusCode = (xml) => Number((xml.match(/status_code="(\d+)"/) || [])[1])

// Step 1 only: returns a promise that resolves when the operator answers (or the request ends).
export function startPairing(client, uniqueid, devicename) {
  const salt = crypto.randomBytes(16)
  const pending = pairGet({ uniqueid, devicename, updateState: 1, phrase: 'getservercert', salt: hex(salt), clientcert: hex(Buffer.from(client.pem)) })
  return { salt, pending }
}

// Steps 2-4 with the PIN the "device" shows. Returns the server's final paired flag.
export async function finishPairing(client, uniqueid, salt, pin) {
  const key = sha256(salt, Buffer.from(pin)).subarray(0, 16)
  const challenge = crypto.randomBytes(16)
  const r2 = await pairGet({ uniqueid, clientchallenge: hex(ecb(key, challenge, true)) })
  const resp = Buffer.from(tag(r2, 'challengeresponse') || '', 'hex')
  if (resp.length < 48) return { step: 'clientchallenge', xml: r2 }
  const plain = ecb(key, resp, false)
  const serverchallenge = plain.subarray(32, 48)
  const clientsecret = crypto.randomBytes(16)
  const r3 = await pairGet({ uniqueid, serverchallengeresp: hex(ecb(key, sha256(serverchallenge, client.sig, clientsecret), true)) })
  if (!tag(r3, 'pairingsecret')) return { step: 'serverchallengeresp', xml: r3 }
  const signature = crypto.sign('sha256', clientsecret, client.key)
  const r4 = await pairGet({ uniqueid, clientpairingsecret: hex(Buffer.concat([clientsecret, signature])) })
  return { step: 'done', paired: tag(r4, 'paired') === '1', xml: r4 }
}
