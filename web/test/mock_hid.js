// SPDX-License-Identifier: GPL-3.0-or-later
// Fake navigator.hid: a Mouse GPL / stock mouse (3402:0200) and the Sino Wealth ISP bootloader (0603:1020).
// Injected before the studio page loads. window.__MOCK_INIT = { full32k_b64, startGpl } is set by the runner.
(() => {
  const I = window.__MOCK_INIT;
  const b64 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
  const flash = b64(I.full32k_b64);               // whole chip; app = first 28 KiB
  const state = { log: [], errors: [], downloads: [], gpl: I.startGpl, mode: "app", ov: [null, null, null, null, null, null, null] };
  window.__mock = state;
  const listeners = { connect: [], disconnect: [] };
  const fire = (t, device) => listeners[t].forEach(f => f({ device }));
  const dv = arr => new DataView(Uint8Array.from(arr).buffer);
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  // ---------- GPL firmware model ----------
  const defaults = () => { const c = new Uint8Array(64);
    c.set([0x4D, 2, 4, 1, 0x0B, 0x15, 0x2A, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 1, 2, 4, 5, 1, 2, 4, 5, 7, 1, 4, 0, 240, 0, 1, 160]);
    c.set([1,1,0, 1,2,0, 1,4,0, 1,8,0, 1,16,0, 4,0,0, 8,0,0, 8,2,0], 28);
    c.set([0, 3, 5, 0x00, 0x80, 0xFF], 52); return c; };
  let saved = { cfg: defaults(), macros: Array.from({ length: 8 }, () => new Uint8Array(64)) };
  let live = { cfg: saved.cfg.slice(), macros: saved.macros.map(m => m.slice()) };
  state.fw = () => live; state.savedFw = () => saved;
  let resp = new Uint8Array(32);
  function vendor(b) {
    const r = new Uint8Array(32); r[0] = b[0]; const d = r.subarray(2);
    const [cmd, a1, a2, a3] = b;
    switch (cmd) {
      case 1: d.set([0x4D, 0x47, 1, 3, 0x30, 1, 0, live.cfg[3], live.cfg[4 + live.cfg[3]], live.cfg[21], 0]); break;
      case 2: { const n = Math.min(24, 64 - a1); d[0] = a1; d[1] = n; d.set(live.cfg.subarray(a1, a1 + n), 2); break; }
      case 3: if (a1 + a2 > 64 || a2 > 24) { r[1] = 2; break; }
              live.cfg.set(b.subarray(3, 3 + a2), a1);
              for (let i = 4; i < 12; i++) live.cfg[i] = Math.max(1, Math.min(0x3F, live.cfg[i]));   // clamp like the fw
              if (live.cfg[2] < 1 || live.cfg[2] > 8) live.cfg[2] = 4; break;
      case 4: saved = { cfg: live.cfg.slice(), macros: live.macros.map(m => m.slice()) }; break;
      case 5: { const m = live.macros; live.cfg = defaults(); live.macros = m; break; }
      case 6: live = { cfg: saved.cfg.slice(), macros: saved.macros.map(m => m.slice()) }; break;
      case 7: { const n = Math.min(24, 64 - a2); d[0] = a1; d[1] = a2; d[2] = n; d.set(live.macros[a1].subarray(a2, a2 + n), 3); break; }
      case 8: live.macros[a1].set(b.subarray(4, 4 + a3), a2); break;
      case 9: d[0] = a1; d[1] = a2; for (let i = 0; i < a2; i++) d[2 + i] = (a1 + i) === 0 ? 0x30 : (a1 + i); break;
      case 10: break;
      case 12: d.set([0, 1, 5, 0, 0xFE, 0xFF, 1, 3, 0, 0, 0x34, 0x02]); break;
      case 13: state.log.push("play " + a1); break;
      case 15: state.log.push("ledtest " + a1); d[0] = a1; break;
      case 16: for (let i = 0; i < 7; i++) if (a1 >> i & 1) state.ov[i] = b[5] ? [b[5], a2, a3, b[4]] : null;
               d[0] = state.ov.reduce((m, o, i) => m | (o ? 1 << i : 0), 0); break;
      default: r[1] = 2;
    }
    resp = r;
  }

  // ---------- devices ----------
  class Dev {
    constructor(vid, pid, name, reports) {
      this.vendorId = vid; this.productId = pid; this.productName = name; this.opened = false;
      this.collections = [{ usagePage: 0xFF00, usage: 1, featureReports: reports.map(id => ({ reportId: id })) }];
      this.gone = false;
    }
    async open() { if (this.gone) throw new Error("device gone"); this.opened = true; }
    async close() { this.opened = false; }
    check() { if (this.gone) throw new DOMException("device disconnected", "NotFoundError"); if (!this.opened) throw new DOMException("not opened", "InvalidStateError"); }
  }
  class MouseDev extends Dev {
    constructor(gpl) { super(0x3402, 0x0200, gpl ? "Wired Gaming Mouse GPL" : "Wired Gaming Mouse", gpl ? [5, 8] : [5]); }
    async sendFeatureReport(id, data) {
      this.check(); const b = new Uint8Array(data.buffer || data);
      if (id === 5 && b[0] === 0x75) { state.log.push("mouse: enter ISP"); setTimeout(() => toIsp(), 50); return; }
      if (id === 8 && state.gpl) { vendor(b); return; }
      throw new DOMException("report not supported", "NotAllowedError");
    }
    async receiveFeatureReport(id) {
      this.check(); if (id !== 8 || !state.gpl) throw new DOMException("no report", "NotAllowedError");
      await sleep(1); return dv([8, ...resp]);             // Linux style: report ID included
    }
  }
  let readPtr = -1, writePtr = -1, enabled = false;
  class IspDev extends Dev {
    constructor() { super(0x0603, 0x1020, "ISP", [5, 6]); }
    async sendFeatureReport(id, data) {
      this.check(); const b = new Uint8Array(data.buffer || data);
      if (id === 5) {
        const addr = b[1] | (b[2] << 8);
        if (b[0] === 0x45) { flash.fill(0, 0, 0x7000); state.log.push("isp: erase"); await sleep(50); }
        else if (b[0] === 0x52) { readPtr = addr; writePtr = -1; }
        else if (b[0] === 0x57) { writePtr = addr; readPtr = -1; }
        else if (b[0] === 0x55) { enabled = true; state.log.push("isp: enable"); }
        else if (b[0] === 0x5A) { state.log.push("isp: reboot"); setTimeout(() => toApp(), 50); }
        else state.errors.push("unknown isp cmd " + b[0]);
        return;
      }
      if (id === 6) {
        if (b[0] !== 0x77 || b.length !== 0x801 || writePtr < 0) { state.errors.push(`bad write packet len=${b.length} hdr=${b[0]} ptr=${writePtr}`); return; }
        if (writePtr >= 0x7000) { state.errors.push("write into bootloader!"); return; }
        flash.set(b.subarray(1), writePtr); writePtr += 0x800;
        if (writePtr === 0x7000) {   // bootloader stores the reset target at 0x6FFC/D, then hides it on read-back
          if (flash[0x6FFC] !== flash[1] || flash[0x6FFD] !== flash[2]) state.errors.push("reset vector copy missing at 0x6FFC");
          state.vec = [flash[1], flash[2]]; flash[0x6FFC] = 0; flash[0x6FFD] = 0;
        }
        return;
      }
      state.errors.push("bad isp report " + id);
    }
    async receiveFeatureReport(id) {
      this.check();
      if (id !== 6 || readPtr < 0) { state.errors.push("bad isp read"); throw new DOMException("x", "NotAllowedError"); }
      const out = [6, 0x72, ...flash.subarray(readPtr, readPtr + 0x800)]; readPtr += 0x800; return dv(out);
    }
  }
  let devices = [new MouseDev(state.gpl)];
  let granted = new Set(I.preGranted ? devices : []);
  function swap(newDev, grant) {
    for (const d of devices) { d.gone = true; d.opened = false; fire("disconnect", d); }
    devices = [newDev];
    if (grant) granted.add(newDev);
    setTimeout(() => fire("connect", newDev), 0);
  }
  function toIsp() { state.mode = "isp"; swap(new IspDev(), I.ispPreGranted); }
  function toApp() {
    state.mode = "app";
    const s = new TextDecoder("utf-16le").decode(flash.subarray(0, 0x7000));
    const s2 = new TextDecoder("utf-16le").decode(flash.subarray(1, 0x7000));
    state.gpl = s.includes("GPLv3-MG") || s2.includes("GPLv3-MG");
    // a fresh flash wipes the config area: firmware boots with defaults
    saved = { cfg: defaults(), macros: Array.from({ length: 8 }, () => new Uint8Array(64)) };
    live = { cfg: saved.cfg.slice(), macros: saved.macros.map(m => m.slice()) };
    const d = new MouseDev(state.gpl);
    // Chrome keeps permission for the same VID/PID/serial; the GPL serial differs from stock, so model "regrant" as an option
    swap(d, I.regrantAfterFlash);
  }
  state.flash = flash;
  const hid = {
    async getDevices() { return devices.filter(d => granted.has(d) && !d.gone); },
    async requestDevice({ filters }) {
      if (!navigator.userActivation.isActive) throw new DOMException("Must be handling a user gesture to show a permission request.", "SecurityError");
      const m = devices.filter(d => !d.gone && filters.some(f => f.vendorId === d.vendorId && f.productId === d.productId));
      m.forEach(d => granted.add(d)); state.log.push("chooser: " + m.map(d => d.productName).join(",")); return m;
    },
    addEventListener(t, f) { listeners[t].push(f); },
  };
  Object.defineProperty(Navigator.prototype, "hid", { get: () => hid, configurable: true });
  const oc = URL.createObjectURL;
  URL.createObjectURL = blob => { state.downloads.push(blob.size); return oc(blob); };
  HTMLAnchorElement.prototype.click = function () { state.downloads.push(this.download); };
  window.confirm = msg => { state.log.push("confirm: " + msg.slice(0, 40)); return I.confirmAnswer !== false; };
})();
