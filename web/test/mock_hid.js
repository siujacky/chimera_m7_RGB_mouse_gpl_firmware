// SPDX-License-Identifier: GPL-3.0-or-later
// Fake navigator.hid: a Mouse GPL / stock mouse (3402:0200) and the Sino Wealth ISP bootloader (0603:1020).
// Injected before the studio page loads. window.__MOCK_INIT = { full32k_b64, startGpl, startIsp, ... } is set by the runner.
(() => {
  const I = window.__MOCK_INIT;
  const b64 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
  const flash = b64(I.full32k_b64);               // whole chip; app = first 28 KiB
  if (!I.rawBootVec && flash[0] === 0x02 && !(flash[1] === 0x70 && flash[2] === 0x00)) {
    // Model on-chip layout of a valid flashed chip: 0x0000 holds LJMP 7000 and 0x6FFB..0x6FFD holds LJMP <reset>
    flash[0x6FFB] = 0x02; flash[0x6FFC] = flash[1]; flash[0x6FFD] = flash[2];
    flash[0] = 0x02; flash[1] = 0x70; flash[2] = 0x00;
  }
  const state = {
    log: [], errors: [], downloads: [],
    gpl: !!I.startGpl, mode: I.startIsp ? "isp" : "app",
    ov: [null, null, null, null, null, null, null],
    liveAcc: { dx: 120, dy: -45, wheel: 2 },      // pre-accumulated motion before Live View starts
  };
  window.__mock = state;
  const listeners = { connect: [], disconnect: [] };
  const fire = (t, device) => listeners[t].forEach(f => f({ device }));
  const dv = arr => new DataView(Uint8Array.from(arr).buffer);
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  // ---------- GPL firmware model ----------
  const defaults = () => {
    const c = new Uint8Array(64);
    c.set([0x4D, 2, 8, 3, 0x07, 0x0B, 0x0E, 0x15, 0x20, 0x2A, 0x35, 0x3F, 1, 3, 2, 6, 4, 5, 3, 7, 7, 1, 4, 0, 120, 0, 10, 160]);
    c.set([1,1,0, 1,2,0, 1,4,0, 1,8,0, 1,16,0, 4,5,0, 8,0,0, 8,2,0], 28);
    c.set([0, 9, 5, 0x00, 0x80, 0xFF], 52);
    return c;
  };
  let saved = { cfg: defaults(), macros: Array.from({ length: 8 }, () => new Uint8Array(64)) };
  let live = { cfg: saved.cfg.slice(), macros: saved.macros.map(m => m.slice()) };
  state.fw = () => live; state.savedFw = () => saved;
  let resp = new Uint8Array(32);
  function vendor(b) {
    const r = new Uint8Array(32); r[0] = b[0]; const d = r.subarray(2);
    const [cmd, a1, a2, a3] = b;
    switch (cmd) {
      case 1: d.set([0x4D, 0x47, 1, 9, 0x30, 1, 0, live.cfg[3], live.cfg[4 + live.cfg[3]], live.cfg[21], 0]); break;
      case 2: { const n = Math.min(24, 64 - a1); d[0] = a1; d[1] = n; d.set(live.cfg.subarray(a1, a1 + n), 2); break; }
      case 3:
        if (a1 + a2 > 64 || a2 > 24) { r[1] = 2; break; }
        live.cfg.set(b.subarray(3, 3 + a2), a1);
        for (let i = 4; i < 12; i++) live.cfg[i] = Math.max(1, Math.min(0x3F, live.cfg[i]));
        if (live.cfg[2] < 1 || live.cfg[2] > 8) live.cfg[2] = 8;
        if (live.cfg[3] >= live.cfg[2]) live.cfg[3] = 0;
        break;
      case 4: saved = { cfg: live.cfg.slice(), macros: live.macros.map(m => m.slice()) }; break;
      case 5: {
        live.cfg = defaults();
        if (a2) live.macros = Array.from({ length: 8 }, () => new Uint8Array(64));
        if (a1) saved = { cfg: live.cfg.slice(), macros: live.macros.map(m => m.slice()) };
        break;
      }
      case 6: live = { cfg: saved.cfg.slice(), macros: saved.macros.map(m => m.slice()) }; break;
      case 7: { const n = Math.min(24, 64 - a2); d[0] = a1; d[1] = a2; d[2] = n; d.set(live.macros[a1].subarray(a2, a2 + n), 3); break; }
      case 8: live.macros[a1].set(b.subarray(4, 4 + a3), a2); break;
      case 9: d[0] = a1; d[1] = a2; for (let i = 0; i < a2; i++) d[2 + i] = (a1 + i) === 0 ? 0x30 : (a1 + i); break;
      case 10: break;
      case 12: {
        const dx = state.liveAcc.dx, dy = state.liveAcc.dy, w = state.liveAcc.wheel;
        d.set([0, dx || dy ? 0x80 : 0, dx & 0xFF, (dx >> 8) & 0xFF, dy & 0xFF, (dy >> 8) & 0xFF, w & 0xFF, 3, 0, 0, 0x34, 0x02, 0xE8, 0x03]);
        state.liveAcc = { dx: 0, dy: 0, wheel: 0 };
        break;
      }
      case 13: state.log.push("play " + a1); break;
      case 15: state.log.push("ledtest " + a1); d[0] = a1; break;
      case 16:
        for (let i = 0; i < 7; i++) if ((a1 >> i) & 1) state.ov[i] = b[5] ? [b[5], a2, a3, b[4]] : null;
        d[0] = state.ov.reduce((m, o, i) => m | (o ? 1 << i : 0), 0);
        break;
      case 17:
        if (!(a1 & 0x7F)) { for (let i = 0; i < 7; i++) state.ov[i] = null; }
        else { for (let i = 0; i < 7; i++) if ((a1 >> i) & 1) state.ov[i] = [1, b[2 + 3 * i], b[3 + 3 * i], b[4 + 3 * i]]; }
        d[0] = state.ov.reduce((m, o, i) => m | (o ? 1 << i : 0), 0);
        break;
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

  // Exact SHXSD2962 bootloader model (verified against 0x7000..0x7FFF disassembly)
  let readPtr = -1, writePtr = -1, enabled = false;
  class IspDev extends Dev {
    constructor() { super(0x0603, 0x1020, "ISP", [5, 6]); }
    async sendFeatureReport(id, data) {
      this.check(); const b = new Uint8Array(data.buffer || data);
      if (id === 5) {
        const addr = b[1] | (b[2] << 8);
        if (b[0] === 0x45) {
          flash.fill(0, 0, 0x7000);
          flash[0] = 0x02; flash[1] = 0x70; flash[2] = 0x00; // L_7395..L_73B6
          enabled = true;
          state.log.push("isp: erase");
          await sleep(50);
        } else if (b[0] === 0x52) { readPtr = addr; writePtr = -1; }
        else if (b[0] === 0x57) { writePtr = addr; readPtr = -1; }
        else if (b[0] === 0x55) {
          flash[0x6FFB] |= 0x02;                             // L_73AD writes 0x02 to 0x6FFB!
          enabled = true;
          state.log.push("isp: enable");
        } else if (b[0] === 0x5A) { state.log.push("isp: reboot"); setTimeout(() => toApp(), 50); }
        else state.errors.push("unknown isp cmd " + b[0]);
        return;
      }
      if (id === 6) {
        if (b[0] !== 0x77 || b.length !== 0x801 || writePtr < 0) { state.errors.push(`bad write packet len=${b.length} hdr=${b[0]} ptr=${writePtr}`); return; }
        if (writePtr >= 0x7000) { state.errors.push("write into bootloader!"); return; }
        if (writePtr === 0) {
          // L_72E6..L_7304: page 0 write relocates bytes 1..2 to 0x6FFC..0x6FFD and skips 0x0000..0x0002
          flash[0x6FFC] |= b[2];
          flash[0x6FFD] |= b[3];
          state.vec = [b[2], b[3]];
          for (let i = 3; i < 0x800; i++) flash[i] |= b[1 + i];
        } else {
          for (let i = 0; i < 0x800; i++) flash[writePtr + i] |= b[1 + i];
        }
        writePtr += 0x800;
        return;
      }
      state.errors.push("bad isp report " + id);
    }
    async receiveFeatureReport(id) {
      this.check();
      if (id !== 6 || readPtr < 0 || !enabled) { state.errors.push("bad isp read"); throw new DOMException("x", "NotAllowedError"); }
      const page = flash.slice(readPtr, readPtr + 0x800);
      if (readPtr === 0) {
        // L_7157..L_7192: byte 0 is always 0x02, bytes 1..2 come from 0x6FFC..0x6FFD
        page[0] = 0x02; page[1] = flash[0x6FFC]; page[2] = flash[0x6FFD];
      }
      if (readPtr <= 0x6FFB && readPtr + 0x800 > 0x6FFB) {
        // L_720E..L_723D: 0x6FFB..0x6FFD read back as 0x00
        page[0x6FFB - readPtr] = 0; page[0x6FFC - readPtr] = 0; page[0x6FFD - readPtr] = 0;
      }
      readPtr += 0x800;
      return dv([6, 0x72, ...page]);
    }
  }

  // Reconstruct logical 28 KiB image (as sinowisp/ISP readback sees it) for test assertions
  state.logicalApp = () => {
    const a = flash.slice(0, 0x7000);
    a[0] = 0x02; a[1] = flash[0x6FFC]; a[2] = flash[0x6FFD];
    a[0x6FFB] = 0; a[0x6FFC] = 0; a[0x6FFD] = 0;
    return a;
  };

  let devices = [I.startIsp ? new IspDev() : new MouseDev(state.gpl)];
  let granted = new Set(I.preGranted ? devices : []);
  function swap(newDev, grant) {
    for (const d of devices) { d.gone = true; d.opened = false; fire("disconnect", d); }
    devices = [newDev];
    if (grant) granted.add(newDev);
    setTimeout(() => fire("connect", newDev), 0);
  }
  function toIsp() { enabled = false; readPtr = writePtr = -1; state.mode = "isp"; swap(new IspDev(), I.ispPreGranted); }
  function toApp() {
    const vec = (flash[0x6FFC] << 8) | flash[0x6FFD];
    if (flash[0x6FFB] !== 0x02) { toIsp(); return; }       // L_7017: stays in bootloader when 0x6FFB != 0x02
    if (vec < 0x0040 || vec >= 0x7000) {
      state.errors.push(`rebooted into unbootable reset vector 0x${vec.toString(16)}!`);
      return;
    }
    state.mode = "app";
    const s = new TextDecoder("utf-16le").decode(flash.subarray(0, 0x7000));
    const s2 = new TextDecoder("utf-16le").decode(flash.subarray(1, 0x7000));
    state.gpl = s.includes("GPLv3-MG") || s2.includes("GPLv3-MG");
    saved = { cfg: defaults(), macros: Array.from({ length: 8 }, () => new Uint8Array(64)) };
    live = { cfg: saved.cfg.slice(), macros: saved.macros.map(m => m.slice()) };
    const d = new MouseDev(state.gpl);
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
