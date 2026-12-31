// SPDX-License-Identifier: GPL-3.0-or-later
// Drives release/mouse_gpl_studio.html in headless Chrome over CDP with mock_hid.js.
// usage: node run_studio_test.mjs <studio.html> <factory_full_32k.bin> <isp.bin>
import { spawn } from "node:child_process";
import { readFileSync, mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

const [page, factory, ispBin] = process.argv.slice(2).map(p => resolve(p));
const mock = readFileSync(new URL("./mock_hid.js", import.meta.url), "utf8");
const factoryBytes = readFileSync(factory);
const factoryB64 = factoryBytes.toString("base64");
const image = readFileSync(ispBin);
const sleep = ms => new Promise(r => setTimeout(r, ms));
let failures = 0;
const check = (ok, msg) => { console.log(`${ok ? "  ok  " : "  FAIL"} ${msg}`); if (!ok) failures++; };

const port = 9400 + Math.floor(Math.random() * 400);
const chrome = spawn("google-chrome-stable", [
  "--headless=new",
  "--disable-background-timer-throttling",
  "--disable-renderer-backgrounding",
  "--disable-backgrounding-occluded-windows",
  `--remote-debugging-port=${port}`,
  "--no-first-run",
  "--no-default-browser-check",
  `--user-data-dir=${mkdtempSync(join(tmpdir(), "studio-"))}`,
  "about:blank",
], { stdio: "ignore" });

let target;
for (let i = 0; i < 50 && !target; i++) {
  await sleep(200);
  try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(t => t.type === "page"); } catch {}
}
const ws = new WebSocket(target.webSocketDebuggerUrl);
await new Promise(r => ws.onopen = r);
let id = 0; const pending = new Map(); const consoleErrors = [];
ws.onmessage = e => {
  const m = JSON.parse(e.data);
  if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
  if (m.method === "Runtime.exceptionThrown") consoleErrors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
  if (m.method === "Runtime.consoleAPICalled" && m.params.type === "error") consoleErrors.push(m.params.args.map(a => a.value).join(" "));
};
const cdp = (method, params = {}) => new Promise(r => { const i = ++id; pending.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
const ev = async (expr, gesture = false) => {
  const r = await cdp("Runtime.evaluate", { expression: expr, awaitPromise: true, returnByValue: true, userGesture: gesture });
  if (r.result.exceptionDetails) throw new Error(expr + " -> " + JSON.stringify(r.result.exceptionDetails.exception?.description));
  return r.result.result.value;
};
const click = sel => ev(`document.querySelector(${JSON.stringify(sel)}).click()`, true);
const settle = async () => { for (let i = 0; i < 3; i++) { await ev(`queue.then(() => new Promise(r => setTimeout(r, 60)))`); } };
const waitFor = async (expr, ms = 25000) => { for (let t = 0; t < ms; t += 100) { if (await ev(expr)) { await settle(); return true; } await sleep(100); } return false; };
await cdp("Runtime.enable"); await cdp("Page.enable");

async function load(init) {
  const s = await cdp("Page.addScriptToEvaluateOnNewDocument", { source: `window.__MOCK_INIT=${JSON.stringify(init)};\n${mock}` });
  await cdp("Page.navigate", { url: "file://" + page });
  await sleep(600);
  await cdp("Page.removeScriptToEvaluateOnNewDocument", { identifier: s.result.identifier });
}
const logText = () => ev(`document.getElementById("log").textContent`);
const mockFlashMatches = async () => {
  const got = await ev(`Array.from(__mock.logicalApp())`);
  const exp = Array.from(image); exp[0x6FFC] = 0; exp[0x6FFD] = 0;
  return got.every((b, i) => b === exp[i]);
};

// ---------- A: brand-new stock mouse, nothing granted, permission lost after flash ----------
console.log("A: stock mouse -> flash built-in firmware");
await load({ full32k_b64: factoryB64, startGpl: false, preGranted: false, ispPreGranted: false, regrantAfterFlash: false });
check((await ev(`document.getElementById("statusText").textContent`)) === "Not connected", "page loads, not connected");
check(await ev(`document.querySelector('[data-tab=dpi]').disabled`), "config tabs disabled before connecting");
await click("#btnConnect");
check(await waitFor(`document.getElementById("statusText").textContent.includes("stock firmware")`), "stock mouse detected, firmware tab offered");
await click("#btnFlash");
for (let t = 0; t < 30000; t += 200) {
  if (await ev(`!document.getElementById("btnPickIsp").hidden`)) { await click("#btnPickIsp"); break; }
  if (await ev(`__mock.mode === "isp" && document.getElementById("log").textContent.includes("Reading the whole chip")`)) break;
  await sleep(200);
}
check(await waitFor(`/Click \\"Connect mouse\\"|Mouse is back|ERROR/.test(document.getElementById("log").textContent)`, 60000), "flash finished");
let L = await logText();
check(L.includes("Bootloader: known") && L.includes("stock firmware (known version)"), "real factory dump recognised: known bootloader + known stock firmware");
check(L.includes("Verified all 28,672 bytes"), "read-back verify passed");
check(!L.includes("ERROR"), "no errors in log");
check((await ev(`__mock.downloads`)).includes("mouse_stock_backup_28k.bin"), "stock backup offered for download");
check(await mockFlashMatches(), "chip now holds exactly the built-in GPL image");
check(JSON.stringify(await ev(`__mock.vec`)) === JSON.stringify([image[1], image[2]]), "reset vector copy written to 0x6FFC/D during the write");
check((await ev(`__mock.errors`)).length === 0, "bootloader never written, protocol errors: none");
await waitFor(`!flashing`);
await click("#btnConnect");
check(await waitFor(`document.getElementById("statusText").textContent.startsWith("Mouse GPL v1.8")`), "reconnect shows Mouse GPL v1.8: " + await ev(`document.getElementById("statusText").textContent`));
check(!(await ev(`document.querySelector('[data-tab=dpi]').disabled`)), "config tabs enabled");

// ---------- B: GPL mouse, change settings, test defaults/live view, reflash keeping settings ----------
console.log("B: Mouse GPL -> edit settings -> defaults keeps macros -> live view flush -> reflash keeping settings");
const gplChip = Buffer.alloc(0x8000); image.copy(gplChip, 0); factoryBytes.copy(gplChip, 0x7000, 0x7000);
await load({ full32k_b64: gplChip.toString("base64"), startGpl: true, preGranted: true, ispPreGranted: true, regrantAfterFlash: true });
check(await waitFor(`document.getElementById("statusText").textContent.startsWith("Mouse GPL")`), "auto-connects to a granted mouse: " + await ev(`document.getElementById("statusText").textContent`));
await ev(`document.getElementById("macroAdd").click(); document.getElementById("macroAdd").click();`, true);
await ev(`(()=>{const s=document.querySelectorAll("#macroTable tbody tr")[1].querySelector("select"); s.value="2"; s.dispatchEvent(new Event("change"));})()`);
await click("#macroWrite");
check(await waitFor(`__mock.fw().macros[0][0] === 2 && __mock.fw().macros[0][1] === 1 && __mock.fw().macros[0][4] === 2`), "macro 1 written (key down A, key up A)");
await click("#macroPlay"); check(await waitFor(`__mock.log.includes("play 0")`), "test play sends PLAY_MACRO");
await ev(`(()=>{const s=document.getElementById("poll"); s.value="4"; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[21] === 4`), "poll changed to 250 Hz before testing defaults");
await click("#btnDefaults");
check(await waitFor(`__mock.fw().cfg[2] === 8 && __mock.fw().cfg[53] === 9 && __mock.fw().cfg[24] === 120 && __mock.fw().cfg[26] === 10 && __mock.fw().cfg[21] === 1 && __mock.fw().macros[0][0] === 2`), "Factory defaults resets settings (8 DPI stages, All off, 120 s / 10 px keep-awake) and preserves macros");
await ev(`document.querySelector("[data-tab=live]").click()`);
await click("#liveToggle");
await sleep(260);
check((await ev(`document.getElementById("lvDx").textContent`)) === "0", "Live View Start flushes pre-accumulated motion before summing");
await click("#liveToggle");
await ev(`(()=>{const n=document.querySelectorAll("#dpiTable tbody tr")[2].querySelectorAll("input")[1]; n.value="1600"; n.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[6] === 42`), "DPI stage 3 set to 1600 CPI -> register 42");
await ev(`(()=>{const s=document.getElementById("dpiCount"); s.value="3"; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[2] === 3`), "stage count -> 3");
await ev(`(()=>{const s=document.querySelectorAll("#btnTable tbody tr")[3].querySelector("select"); s.value="2"; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[28+9] === 2 && __mock.fw().cfg[28+11] === 4`), "button 4 -> keyboard key (default 'A')");
await ev(`(()=>{const s=document.querySelectorAll("#btnTable tbody tr")[3].querySelectorAll("td")[2].querySelectorAll("input")[0]; s.checked=true; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[28+10] === 1`), "button 4 -> Ctrl+A");
await ev(`(()=>{const s=document.getElementById("poll"); s.value="2"; s.dispatchEvent(new Event("change"));})()`);
await ev(`(()=>{const c=document.querySelector("[data-flag='32']"); c.checked=true; c.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[21] === 2 && (__mock.fw().cfg[23] & 32)`), "500 Hz + keep-awake flag");
check(await ev(`document.getElementById("saveState").textContent.includes("Unsaved")`), "unsaved-changes warning shown");
await ev(`(()=>{const s=document.getElementById("ledMode"); s.value="5"; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[53] === 5`), "lighting effect -> custom breathing");
await ev(`(()=>{const s=document.getElementById("ledBright"); s.value="64"; s.dispatchEvent(new Event("change"));})()`);
await ev(`(()=>{const s=document.getElementById("ledColor"); s.value="#ff8800"; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[27] === 64 && __mock.fw().cfg[55] === 255 && __mock.fw().cfg[56] === 0x88 && __mock.fw().cfg[57] === 0`), "brightness 25 % and custom colour #ff8800");
await ev(`(()=>{const c=document.getElementById("ledOn"); c.checked=false; c.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`(__mock.fw().cfg[23] & 16) && (__mock.fw().cfg[23] & 32)`), "lights off sets the LED flag and keeps the other flags");
await ev(`(()=>{const s=document.querySelectorAll("#btnTable tbody tr")[7].querySelector("select"); s.value="8"; s.dispatchEvent(new Event("change"));})()`);
await waitFor(`__mock.fw().cfg[28+21] === 8 && __mock.fw().cfg[28+22] === 0`);
await ev(`(()=>{const s=document.querySelectorAll("#btnTable tbody tr")[7].querySelectorAll("td")[2].querySelector("select"); s.value="1"; s.dispatchEvent(new Event("change"));})()`);
check(await waitFor(`__mock.fw().cfg[28+21] === 8 && __mock.fw().cfg[28+22] === 1`), "profile button -> lighting on/off");
await ev(`document.querySelector("[data-led-test='18']").click()`, true);
check(await waitFor(`__mock.log.includes("ledtest 18")`), "LED check button sends LED_TEST for LED 3");
await ev(`(()=>{const tr=document.querySelectorAll("#ovTable tbody tr")[1]; tr.querySelector("select").value="2"; tr.querySelectorAll("button")[0].click();})()`, true);
check(await waitFor(`JSON.stringify(__mock.ov[1]) === "[2,0,0,255]" && __mock.ov[0] === null`), "LED 2 override: blue, blinking; LED 1 untouched");
check(await waitFor(`document.querySelectorAll("#ovTable .ovState")[1].textContent === "on"`), "override shown as on");
await click("#ovClearAll");
check(await waitFor(`__mock.ov.every(o => o === null) && document.querySelectorAll("#ovTable .ovState")[1].textContent === ""`), "clear all removes the overrides");
await click("#btnSave"); check(await waitFor(`__mock.savedFw().cfg[6] === 42`), "save persists to the mouse");
const before = await ev(`Array.from(__mock.savedFw().cfg)`);
await ev(`document.querySelector("[data-tab=firmware]").click()`);
await click("#btnFlash");
check(await waitFor(`/Mouse is back|ERROR/.test(document.getElementById("log").textContent)`, 60000), "reflash finished");
L = await logText();
check(L.includes("Mouse GPL firmware") && !L.includes("ERROR") && !L.includes("confirm"), "GPL image recognised, no unknown-firmware prompt");
check(!(await ev(`__mock.downloads`)).includes("mouse_stock_backup_28k.bin"), "no stock backup when replacing GPL with GPL");
check(L.includes("Settings restored and saved"), "settings restored after flash");
check(JSON.stringify(await ev(`Array.from(__mock.savedFw().cfg)`)) === JSON.stringify(before), "config identical to before the flash");
check(await ev(`__mock.savedFw().macros[0][0] === 2`), "macro survived the flash");
check((await ev(`__mock.errors`)).length === 0, "no protocol errors");

// ---------- C: unknown firmware -> user cancels ----------
console.log("C: unknown firmware, user declines");
const odd = Buffer.from(gplChip); for (let i = 0x100; i < 0x5000; i++) odd[i] = (i * 7) & 0xFF; odd.fill(0, 0x2700, 0x2900);
const oddU16 = Buffer.from("GPLv3-MG", "utf16le"); for (let i = 0; i < odd.length - oddU16.length; i++) if (odd.subarray(i, i + oddU16.length).equals(oddU16)) odd.fill(0, i, i + 16);
await load({ full32k_b64: odd.toString("base64"), startGpl: false, preGranted: true, ispPreGranted: true, regrantAfterFlash: true, confirmAnswer: false });
await waitFor(`document.getElementById("statusText").textContent.includes("stock")`);
const oddApp = await ev(`Array.from(__mock.logicalApp())`);
await click("#btnFlash");
check(await waitFor(`/Cancelled/.test(document.getElementById("log").textContent)`, 30000), "unknown firmware -> confirmation asked, cancel honoured");
check(JSON.stringify(await ev(`Array.from(__mock.logicalApp())`)) === JSON.stringify(oddApp), "flash untouched after cancel");
check(!(await ev(`__mock.log`)).includes("isp: erase"), "no erase issued");
check((await ev(`__mock.errors`)).length === 0, "rebooted safely into existing valid firmware");

// ---------- D: erased / interrupted mouse already in ISP bootloader ----------
console.log("D: erased mouse in ISP -> backup stays safe in ISP (no 0x6FFB brick) -> flash recovers cleanly");
const erasedChip = Buffer.alloc(0x8000);
erasedChip[0] = 0x02; erasedChip[1] = 0x70; erasedChip[2] = 0x00; // post-0x45 state on real hardware
factoryBytes.copy(erasedChip, 0x7000, 0x7000);
await load({ full32k_b64: erasedChip.toString("base64"), startIsp: true, rawBootVec: true, preGranted: true, ispPreGranted: true, regrantAfterFlash: true });
await ev(`document.querySelector("[data-tab=firmware]").click()`);
await click("#btnBackup");
check(await waitFor(`!flashing && document.getElementById("log").textContent.includes("stays safely in the bootloader")`, 30000), "backup on erased chip keeps mouse in bootloader");
L = await logText();
check(L.includes("Current firmware: empty (erased)"), "erased chip recognised despite bootloader returning 0x02 at byte 0");
check(!(await ev(`__mock.downloads`)).includes("mouse_backup_28k.bin"), "no empty 28k backup downloaded");
check((await ev(`__mock.flash[0x6FFB]`)) === 0, "0x6FFB boot flag cleared back to 0x00 (not left armed at 0x02)");
check((await ev(`__mock.errors`)).length === 0, "never attempted to reboot into empty flash");
await click("#btnFlash");
check(await waitFor(`!flashing && /Mouse is back/.test(document.getElementById("log").textContent)`, 60000), "recovery flash from erased ISP succeeded");
check(!(await ev(`__mock.downloads`)).includes("mouse_stock_backup_28k.bin"), "no bogus stock backup saved from erased chip");
check((await ev(`__mock.errors`)).length === 0, "zero ISP errors during recovery");

check(consoleErrors.length === 0, "no page exceptions" + (consoleErrors.length ? ": " + consoleErrors.join(" | ") : ""));
try { ws.close(); } catch {}
chrome.kill("SIGKILL");
console.log(failures ? `${failures} FAILED` : "ALL STUDIO TESTS PASSED");
process.exit(failures ? 1 : 0);
