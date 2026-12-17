// Screenshot each page of a running Apollo and report browser console errors.
// Usage: node shots.mjs [base] [width] [pages...]
//   base defaults to the test instance (scripts/../test-run, web UI on 48290); the instance must
//   not ask for a password (web_ui_auth = lan, the default). Screenshots go to ./shots.
//   Needs Microsoft Edge and `npm install` in this folder (puppeteer-core).
import puppeteer from 'puppeteer-core'
import path from 'node:path'
import fs from 'node:fs'
import { fileURLToPath } from 'node:url'

const base = process.argv[2] || 'https://localhost:48290'
const width = parseInt(process.argv[3] || '1440', 10)
const pages = process.argv.slice(4).length ? process.argv.slice(4) : ['', 'pin', 'apps', 'config', 'troubleshooting', 'password', 'login', 'welcome']
const out = path.join(path.dirname(fileURLToPath(import.meta.url)), 'shots')
fs.mkdirSync(out, { recursive: true })

const browser = await puppeteer.launch({
  executablePath: 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
  headless: true,
  acceptInsecureCerts: true,
  args: ['--ignore-certificate-errors', '--no-first-run'],
  defaultViewport: { width, height: 940 },
})
for (const p of pages) {
  const page = await browser.newPage()
  const errors = []
  page.on('console', (m) => { if (['error', 'warning'].includes(m.type())) errors.push(`${m.type()}: ${m.text()}`) })
  page.on('pageerror', (e) => errors.push(`pageerror: ${e.message}`))
  page.on('requestfailed', (r) => errors.push(`requestfailed: ${r.url()} ${r.failure()?.errorText}`))
  await page.goto(`${base}/${p}`, { waitUntil: 'networkidle0', timeout: 20000 }).catch((e) => errors.push(`goto: ${e.message}`))
  await new Promise((r) => setTimeout(r, 1200))
  const name = (p || 'index').replace(/\W+/g, '_') + `-${width}.png`
  await page.screenshot({ path: path.join(out, name), fullPage: true })
  console.log(`${p || 'index'} -> ${page.url()}\n  ${errors.join('\n  ') || 'no errors'}`)
  if (errors.length) process.exitCode = 1
  await page.close()
}
await browser.close()
