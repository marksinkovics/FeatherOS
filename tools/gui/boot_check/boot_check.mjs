#!/usr/bin/env node
// Hand check of the boot splash against headless Brave/Chrome (docs/design/M38.md T14, section 7).
import { spawn, execFileSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, "../../..");

function parseArgs() {
  const o = {
    browser: process.env.BROWSER_BIN || "",
    out: "",
    guirender: path.join(repo, "build/unit-tests-ninja/guirender"),
    ffbp: path.join(repo, "initramfs/gui/boot.ffbp"),
    samples: path.join(repo, "tools/gui/boot_samples.txt"),
    art: path.join(repo, "tools/gui/art/boot.json"),
    system: path.join(repo, "initramfs"),
    ffmpeg: "",
    layers: "off",
    supersample: "8",
  };
  const a = process.argv.slice(2);
  for (let i = 0; i < a.length; i += 2) {
    const k = a[i].replace(/^--/, "");
    if (!(k in o) || i + 1 >= a.length) {
      console.error(`usage: boot_check.mjs --out DIR [--browser PATH] [--guirender PATH] [--ffbp F]
       [--samples F] [--art F] [--ffmpeg PATH] [--layers on|off] [--supersample N (0: skip)]   (browser also from $BROWSER_BIN)`);
      process.exit(2);
    }
    o[k] = a[i + 1];
  }
  if (!o.out) {
    console.error("--out DIR is required (outside the repository)");
    process.exit(2);
  }
  if (!o.browser) {
    const defaults = {
      darwin: ["/Applications/Brave Browser.app/Contents/MacOS/Brave Browser",
               "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"],
      linux: ["/usr/bin/brave-browser", "/usr/bin/google-chrome", "/usr/bin/chromium"],
      win32: ["C:\\Program Files\\BraveSoftware\\Brave-Browser\\Application\\brave.exe",
              "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"],
    }[process.platform] || [];
    o.browser = defaults.find((p) => fs.existsSync(p)) || "";
  }
  if (!o.browser) {
    console.error("no browser found: set BROWSER_BIN or pass --browser");
    process.exit(2);
  }
  return o;
}

const W = 1024, H = 768;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function readSamples(file) {
  const rows = [];
  for (const line of fs.readFileSync(file, "utf8").split("\n")) {
    if (!line || line[0] === "#") continue;
    const [n, ms, x, y, angle, fade, so, ss, wm] = line.split(" ").map(Number);
    rows.push({ n, ms, x: x / 256, y: y / 256, angle: angle / 65536, fade: fade / 255,
                so: so / 65536, ss: ss / 65536, wm: wm / 255 });
  }
  return rows;
}

function extractPage(proto) {
  const html = fs.readFileSync(proto, "utf8");
  const css = html.split("\n").filter((l) =>
    /^(#boot[ {,]|#bpbar|#bstage|\.bfall|\.bdrop|\.bfeather|\.brot|\.bshadow|\.b-wm|@keyframes (bfade|bx|by|br|bshadow|fadeIn))/.test(l)).join("\n");
  const vane = html.match(/const VANE = '([^']+)'/)[1];
  const markup = html.match(/<div class="bfall".*?<\/svg><\/div><\/div><\/div><i class="bshadow"><\/i><\/div>/s)[0]
    .replace("${VANE}", vane);
  return { css, markup };
}

// Whole-pixel column as guirender lays it out: top = floor((H - 197) / 2), not the browser's half pixel.
function pageHtml({ css, markup }, layers) {
  return `<!doctype html><meta charset=utf8><style>
svg{display:block;flex:none}
html,body{margin:0;background:#10151f;overflow:hidden;font:13px/16px "Inter",-apple-system,"Segoe UI",Roboto,Helvetica,Arial,sans-serif}
${css}
#boot{justify-content:flex-start;padding:${Math.floor((H - 197) / 2)}px 16px 0}
#bpbar i{transition:none}
${layers ? "" : ".bdrop,.bfeather,.brot{will-change:auto}"}
</style><div id=boot>${markup}<div class="bm b-wm">FeatherOS</div><div id=bpbar><i></i></div><div id=bstage>Starting processors</div></div>`;
}

class Cdp {
  constructor(ws) {
    this.ws = ws; this.id = 0; this.pending = new Map(); this.handlers = [];
    ws.addEventListener("message", (m) => {
      const d = JSON.parse(m.data);
      if (d.id && this.pending.has(d.id)) {
        const { res, rej } = this.pending.get(d.id);
        this.pending.delete(d.id);
        d.error ? rej(new Error(JSON.stringify(d.error))) : res(d.result);
      } else if (d.method) this.handlers.forEach((h) => h(d));
    });
  }
  send(method, params = {}) {
    const id = ++this.id;
    this.ws.send(JSON.stringify({ id, method, params }));
    return new Promise((res, rej) => this.pending.set(id, { res, rej }));
  }
  on(h) { this.handlers.push(h); }
}

function decodePng(buf) {
  let p = 8, w = 0, h = 0, ct = 0; const idat = [];
  while (p < buf.length) {
    const len = buf.readUInt32BE(p), type = buf.toString("latin1", p + 4, p + 8);
    const data = buf.subarray(p + 8, p + 8 + len);
    if (type === "IHDR") { w = data.readUInt32BE(0); h = data.readUInt32BE(4); ct = data[9];
      if (data[8] !== 8 || data[12] !== 0 || (ct !== 2 && ct !== 6)) throw new Error("unsupported PNG"); }
    if (type === "IDAT") idat.push(data);
    p += 12 + len;
  }
  const bpp = ct === 6 ? 4 : 3, stride = w * bpp;
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const rgb = Buffer.alloc(w * h * 3), prev = Buffer.alloc(stride), cur = Buffer.alloc(stride);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)];
    raw.copy(cur, 0, y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let i = 0; i < stride; i++) {
      const a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
      let v = cur[i];
      if (f === 1) v += a; else if (f === 2) v += b; else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) { const pa = Math.abs(b - c), pb = Math.abs(a - c), pc = Math.abs(a + b - 2 * c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
      cur[i] = v & 255;
    }
    for (let x = 0; x < w; x++) for (let k = 0; k < 3; k++) rgb[(y * w + x) * 3 + k] = cur[x * bpp + k];
    cur.copy(prev);
  }
  return { w, h, rgb };
}

function encodePng(w, h, rgb) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) rgb.copy(raw, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3);
  const chunk = (t, d) => { const b = Buffer.alloc(12 + d.length);
    b.writeUInt32BE(d.length, 0); b.write(t, 4, "latin1"); d.copy(b, 8);
    b.writeUInt32BE(zlib.crc32(b.subarray(4, 8 + d.length)), 8 + d.length); return b; };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk("IHDR", ihdr),
    chunk("IDAT", zlib.deflateSync(raw)), chunk("IEND", Buffer.alloc(0))]);
}

function readPpm(file) {
  const b = fs.readFileSync(file);
  let p = 0, tok = [];
  while (tok.length < 4) { while (b[p] <= 32) p++; let s = p; while (b[p] > 32) p++; tok.push(b.toString("latin1", s, p)); }
  p++;
  return { w: +tok[1], h: +tok[2], rgb: b.subarray(p) };
}

function crop(img, x0, y0, w, h) {
  const out = Buffer.alloc(w * h * 3);
  for (let y = 0; y < h; y++) img.rgb.copy(out, y * w * 3, ((y0 + y) * img.w + x0) * 3, ((y0 + y) * img.w + x0 + w) * 3);
  return out;
}

// Regions of the 1024x768 picture, in rows (design 1.1: offsets 0, 118, 164, 181 below the top of 285).
const TOP = Math.floor((H - 197) / 2);
const regions = {
  wordmark: (x, y) => y >= TOP + 118 && y < TOP + 150,
  track: (x, y) => y >= TOP + 164 && y < TOP + 167,
  stage: (x, y) => y >= TOP + 181 && y < TOP + 197,
};
// Everything else (the fall above the wordmark and the empty background) is "fall".

function flatMap(img) {
  const f = new Uint8Array(img.w * img.h);
  for (let y = 0; y < img.h; y++) for (let x = 0; x < img.w; x++) {
    let flat = 1;
    for (let dy = -1; dy <= 1 && flat; dy++) for (let dx = -1; dx <= 1; dx++) {
      const xx = x + dx, yy = y + dy;
      if (xx < 0 || yy < 0 || xx >= img.w || yy >= img.h) continue;
      for (let k = 0; k < 3; k++)
        if (img.rgb[(yy * img.w + xx) * 3 + k] !== img.rgb[(y * img.w + x) * 3 + k]) { flat = 0; break; }
      if (!flat) break;
    }
    f[y * img.w + x] = flat;
  }
  return f;
}

// Edge pixel: not flat in the guirender picture or in the browser's (some neighbour differs).
function compare(br, gr) {
  const fb = flatMap(br), fg = flatMap(gr), res = {};
  for (const name of ["fall", ...Object.keys(regions)]) res[name] = { hist: new Uint32Array(256), boxSum: 0, edgeMax: 0, flatMax: 0, sum: 0, n: 0, edgeN: 0, edgeSum: 0 };
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    let name = "fall";
    for (const k of Object.keys(regions)) if (regions[k](x, y)) { name = k; break; }
    const r = res[name]; let d = 0, s = 0;
    for (let k = 0; k < 3; k++) { const e = Math.abs(br.rgb[(y * W + x) * 3 + k] - gr.rgb[(y * W + x) * 3 + k]); d = Math.max(d, e); s += e; }
    r.sum += s; r.n += 3;
    if (x >= (W - 320) / 2 && x < (W + 320) / 2 && y >= TOP - 160 && y < TOP + 118) r.boxSum += s;
    if (fb[y * W + x] && fg[y * W + x]) r.flatMax = Math.max(r.flatMax, d);
    else { r.hist[d]++; if (d > r.edgeMax) r.at = [x, y]; r.edgeMax = Math.max(r.edgeMax, d); r.edgeN += 3; r.edgeSum += s; }
  }
  return res;
}


// Edge statistics of two same-sized pictures (box region only): histogram of the largest channel
// difference on edge pixels, signed luminance difference by kind of edge.
function edgeStats(a, b) {
  const fa = flatMap(a), fb = flatMap(b), hist = new Uint32Array(256);
  const sign = { shaft: [0, 0, 0], vane: [0, 0, 0] };
  let sum = 0, n = 0, worst = 0, at = null;
  for (let y = 0; y < a.h; y++) for (let x = 0; x < a.w; x++) {
    const i = (y * a.w + x) * 3;
    let d = 0, l = 0;
    for (let k = 0; k < 3; k++) { const e = a.rgb[i + k] - b.rgb[i + k]; d = Math.max(d, Math.abs(e)); sum += Math.abs(e); l += e; }
    n += 3;
    if (fa[y * a.w + x] && fb[y * a.w + x]) continue;
    hist[d]++;
    if (d > worst) { worst = d; at = [x, y]; }
    let shaft = false;
    for (let dy = -1; dy <= 1 && !shaft; dy++) for (let dx = -1; dx <= 1; dx++) {
      const xx = x + dx, yy = y + dy;
      if (xx < 0 || yy < 0 || xx >= a.w || yy >= a.h) continue;
      const j = (yy * a.w + xx) * 3;
      if (b.rgb[j] > 200 && b.rgb[j + 2] < 100) { shaft = true; break; }
    }
    const c = sign[shaft ? "shaft" : "vane"];
    c[0]++; if (l > 0) c[1]++; c[2] += l / 3;
  }
  return { hist, sum, n, sign, worst, at };
}

function downscale(img, f) {
  const w = img.w / f, h = img.h / f, rgb = Buffer.alloc(w * h * 3);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) for (let k = 0; k < 3; k++) {
    let t = 0;
    for (let dy = 0; dy < f; dy++) for (let dx = 0; dx < f; dx++) t += img.rgb[(((y * f + dy) * img.w) + x * f + dx) * 3 + k];
    rgb[(y * w + x) * 3 + k] = Math.round(t / (f * f));
  }
  return { w, h, rgb };
}

function describe(label, parts) {
  const h = new Float64Array(256);
  let edgeN = 0, sum = 0, n = 0;
  const sign = { shaft: [0, 0, 0], vane: [0, 0, 0] };
  for (const p of parts) {
    p.hist.forEach((v, i) => { h[i] += v; edgeN += v; }); sum += p.sum; n += p.n;
    for (const k of Object.keys(sign)) for (let i = 0; i < 3; i++) sign[k][i] += p.sign[k][i];
  }
  let acc = 0, p99 = 0, over = 0, max = 0, esum = 0;
  for (let i = 0; i < 256; i++) { acc += h[i]; if (!p99 && acc >= 0.99 * edgeN) p99 = i; if (i > 24) over += h[i]; if (h[i]) max = i; esum += i * h[i]; }
  const sg = (c) => `${c[0]} px, ${(100 * c[1] / Math.max(1, c[0])).toFixed(0)} percent browser brighter, mean ${(c[2] / Math.max(1, c[0])).toFixed(2)}`;
  return `${label}: edge max ${max}, p99 ${p99}, above 24 ${(100 * over / edgeN).toFixed(2)} percent of ${edgeN}, edge mean ${(esum / edgeN).toFixed(2)}, box mean ${(sum / n).toFixed(3)}; shaft edges ${sg(sign.shaft)}; vane edges ${sg(sign.vane)}`;
}

// Affine matrices as [a, b, c, d, e, f] of CSS matrix(): x' = a x + c y + e, y' = b x + d y + f.
const mul = (m, n) => [m[0] * n[0] + m[2] * n[1], m[1] * n[0] + m[3] * n[1], m[0] * n[2] + m[2] * n[3],
  m[1] * n[2] + m[3] * n[3], m[0] * n[4] + m[2] * n[5] + m[4], m[1] * n[4] + m[3] * n[5] + m[5]];
const move = (x, y) => [1, 0, 0, 1, x, y];
const turn = (deg) => { const r = deg * Math.PI / 180; return [Math.cos(r), Math.sin(r), -Math.sin(r), Math.cos(r), 0, 0]; };
const composite = (drop, feather, rot, o) =>
  mul(mul(mul(mul(drop, feather), move(o[0], o[1])), rot), move(-o[0], -o[1]));

async function main() {
  const opt = parseArgs();
  fs.mkdirSync(opt.out, { recursive: true });
  const art = JSON.parse(fs.readFileSync(opt.art, "utf8"));
  const size = art.feather.size;
  const expectOrigin = [size * art.feather.origin_x_percent / 100, size * art.feather.origin_y_percent / 100];
  const samples = readSamples(opt.samples);
  const page = path.join(opt.out, "boot_page.html");
  fs.writeFileSync(page, pageHtml(extractPage(path.join(repo, "docs/design/gui/prototype.html")), opt.layers === "on"));

  const profile = fs.mkdtempSync(path.join(opt.out, "profile-"));
  const child = spawn(opt.browser, ["--headless=new", "--remote-debugging-port=0", "--remote-debugging-address=127.0.0.1",
    `--user-data-dir=${profile}`, "--no-first-run", "--no-default-browser-check", "--disable-background-networking",
    "--disable-extensions", "--disable-sync", "--force-device-scale-factor=1", "--hide-scrollbars",
    "--host-resolver-rules=MAP * ~NOTFOUND", `--window-size=${W},${H}`, "about:blank"], { stdio: "ignore" });
  const cleanup = () => { try { child.kill("SIGTERM"); } catch {} };
  process.on("exit", cleanup);
  try {
    let port = 0;
    for (let i = 0; i < 100 && !port; i++) {
      await sleep(100);
      try { port = +fs.readFileSync(path.join(profile, "DevToolsActivePort"), "utf8").split("\n")[0]; } catch {}
    }
    if (!port) throw new Error("browser did not start");
    const version = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
    const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    const target = targets.find((t) => t.type === "page");
    const ws = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((r) => ws.addEventListener("open", r));
    const cdp = new Cdp(ws);
    cdp.on((d) => {
      if (d.method === "Fetch.requestPaused") {
        const ok = d.params.request.url.startsWith("file:") || d.params.request.url === "about:blank";
        cdp.send(ok ? "Fetch.continueRequest" : "Fetch.failRequest",
          ok ? { requestId: d.params.requestId } : { requestId: d.params.requestId, errorReason: "BlockedByClient" });
      }
    });
    await cdp.send("Fetch.enable", { patterns: [{ urlPattern: "*" }] });
    await cdp.send("Page.enable");
    await cdp.send("Emulation.setDeviceMetricsOverride", { width: W, height: H, deviceScaleFactor: 1, mobile: false });
    await cdp.send("Page.navigate", { url: "file://" + page });
    await sleep(500);
    const evalJs = async (expression) => {
      const r = await cdp.send("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true });
      if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails));
      return r.result.value;
    };
    const probe = `(t) => {
      document.getAnimations().forEach((a) => { a.pause(); a.currentTime = t; });
      const g = (s) => document.querySelector(s), cs = (e) => getComputedStyle(e);
      const mat = (e) => { const t = cs(e).transform; return t === "none" ? [1, 0, 0, 1, 0, 0] : t.match(/[-0-9.e]+/g).map(Number); };
      return { drop: mat(g(".bdrop")), feather: mat(g(".bfeather")), rot: mat(g(".brot")), shadow: mat(g(".bshadow")),
        origin: cs(g(".brot")).transformOrigin, dropOpacity: +cs(g(".bdrop")).opacity, shadowOpacity: +cs(g(".bshadow")).opacity,
        wordmark: +cs(g(".b-wm")).opacity };
    }`;
    await evalJs(`window.__probe = ${probe}; 0`);

    const shot = async () => decodePng(Buffer.from((await cdp.send("Page.captureScreenshot", { format: "png",
      clip: { x: 0, y: 0, width: W, height: H, scale: 1 } })).data, "base64"));
    const rows = [], pics = [], trace = ["sample,ms,tip_x,tip_y,centre_x,centre_y,tip_x_exp,tip_y_exp,centre_x_exp,centre_y_exp"];
    const box = [(W - size) / 2, TOP];
    let worst = { drop: 0, feather: 0, rot: 0, angle: 0, opacity: 0, shadow: 0, shadowOpacity: 0, wordmark: 0, trace: 0 };
    const toDeg = (mm) => Math.atan2(mm[1], mm[0]) * 180 / Math.PI;
    const sc = size / art.feather.view_box;
    const tip = [7 * sc, 58 * sc], centre = [size / 2, size / 2];
    const apply = (M, p) => [M[0] * p[0] + M[2] * p[1] + M[4] + box[0], M[1] * p[0] + M[3] * p[1] + M[5] + box[1]];
    let sumErr = 0, cnt = 0;
    for (const s of samples) {
      const r = await evalJs(`__probe(${s.ms})`);
      const origin = r.origin.split(" ").map((v) => parseFloat(v));
      const errs = {
        drop: Math.max(Math.abs(r.drop[4] - s.x), Math.abs(r.drop[5]), Math.abs(r.drop[0] - 1), Math.abs(r.drop[3] - 1)),
        feather: Math.max(Math.abs(r.feather[5] - s.y), Math.abs(r.feather[4])),
        angle: Math.abs(toDeg(r.rot) - s.angle),
        rot: Math.max(Math.abs(r.rot[4]), Math.abs(r.rot[5])),
        opacity: Math.abs(r.dropOpacity - s.fade),
        shadow: Math.abs(r.shadow[0] - s.ss),
        shadowOpacity: Math.abs(r.shadowOpacity - s.so),
        wordmark: Math.abs(r.wordmark - s.wm),
      };
      const expected = composite(move(s.x, 0), move(0, s.y), turn(s.angle), expectOrigin);
      const actual = composite(r.drop, r.feather, r.rot, origin);
      const te = apply(expected, tip), ce = apply(expected, centre), ta = apply(actual, tip), ca = apply(actual, centre);
      const terr = Math.max(Math.abs(te[0] - ta[0]), Math.abs(te[1] - ta[1]), Math.abs(ce[0] - ca[0]), Math.abs(ce[1] - ca[1]));
      for (const k of Object.keys(errs)) worst[k] = Math.max(worst[k], errs[k]);
      worst.trace = Math.max(worst.trace, terr);
      sumErr += errs.drop + errs.feather + errs.angle; cnt += 3;
      trace.push([s.n, s.ms, ...ta, ...ca, ...te, ...ce].map((v) => typeof v === "number" ? v.toFixed(3) : v).join(","));
      const png = await shot();
      const ppm = path.join(opt.out, "gr.ppm");
      execFileSync(opt.guirender, ["boot", "--size", `${W}x${H}`, "--sample", String(s.n), "--bar", "0", "--stage", "0",
        "--file", opt.ffbp, "--out", ppm]);
      const gr = readPpm(ppm);
      pics.push({ s, png, gr, cmp: compare(png, gr) });
      rows.push({ n: s.n, ...errs, terr });
    }
    // The bar: the last sample with the bar at other widths and stages.
    const bars = [];
    const stageText = ["Starting processors", "Mounting the system disk", "Starting services", "Starting the desktop"];
    for (const [bar, stage] of [[26, 0], [84, 1], [141, 2], [194, 3], [220, 3]]) {
      await evalJs(`__probe(2300); document.querySelector("#bpbar i").style.width="${bar}px"; document.querySelector("#bstage").textContent=${JSON.stringify(stageText[stage])}; 0`);
      const png = await shot();
      const ppm = path.join(opt.out, "gr.ppm");
      execFileSync(opt.guirender, ["boot", "--size", `${W}x${H}`, "--sample", "115", "--bar", String(bar), "--stage", String(stage),
        "--file", opt.ffbp, "--out", ppm]);
      bars.push({ bar, stage, cmp: compare(png, readPpm(ppm)) });
    }

    const superLines = [];
    const ss = +opt.supersample;
    if (ss > 0) {
      const bx = (W - 320) / 2, by = TOP - 160, bw = 320, bh = 278;
      const parts = { low: [], high: [], self: [] };
      for (let n = 4; n < samples.length; n += 5) {
        await cdp.send("Emulation.setDeviceMetricsOverride", { width: W, height: H, deviceScaleFactor: ss, mobile: false });
        await evalJs(`__probe(${samples[n].ms}); 0`);
        const big = decodePng(Buffer.from((await cdp.send("Page.captureScreenshot", { format: "png",
          clip: { x: bx, y: by, width: bw, height: bh, scale: 1 } })).data, "base64"));
        const down = downscale(big, big.w / bw);
        const mk = (img) => ({ w: bw, h: bh, rgb: crop(img, bx, by, bw, bh) });
        const gr = mk(pics[n].gr), low = mk(pics[n].png);
        parts.high.push(edgeStats(down, gr)); parts.low.push(edgeStats(low, gr)); parts.self.push(edgeStats(low, down));
      }
      await cdp.send("Emulation.setDeviceMetricsOverride", { width: W, height: H, deviceScaleFactor: 1, mobile: false });
      superLines.push(describe("1x browser vs guirender, 24 samples (fall box)", parts.low),
        describe(`${ss}x browser box-filtered vs guirender`, parts.high),
        describe(`1x browser vs its own ${ss}x`, parts.self));
    }

    fs.writeFileSync(path.join(opt.out, "trace.csv"), trace.join("\n") + "\n");
    fs.writeFileSync(path.join(opt.out, "matrices.csv"), "sample,drop,feather,rot_translation,angle_deg,opacity,shadow_scale,shadow_opacity,wordmark,trace\n" +
      rows.map((r) => [r.n, r.drop, r.feather, r.rot, r.angle, r.opacity, r.shadow, r.shadowOpacity, r.wordmark, r.terr].map((v) => +v.toFixed(5)).join(",")).join("\n") + "\n");

    // Contact sheet: browser left, guirender right, 12 samples.
    const pick = [0, 8, 17, 28, 45, 52, 57, 58, 75, 95, 104, 115];
    const cw = 320, ch = 380, cx0 = (W - cw) / 2, cy0 = TOP - 160, cols = 3, gap = 6;
    const sw = cols * (2 * cw + gap) + (cols + 1) * gap, sh = Math.ceil(pick.length / cols) * (ch + gap) + gap;
    const sheet = Buffer.alloc(sw * sh * 3, 0x40);
    pick.forEach((n, i) => {
      const p = pics[n], ox = gap + (i % cols) * (2 * cw + 2 * gap), oy = gap + Math.floor(i / cols) * (ch + gap);
      [[p.png, 0], [p.gr, cw]].forEach(([img, dx]) => {
        const c = crop(img, cx0, cy0, cw, ch);
        for (let y = 0; y < ch; y++) c.copy(sheet, ((oy + y) * sw + ox + dx) * 3, y * cw * 3, (y + 1) * cw * 3);
      });
    });
    fs.writeFileSync(path.join(opt.out, "contact_sheet.png"), encodePng(sw, sh, sheet));
    {
      const ff = opt.ffmpeg || "ffmpeg";
      try {
        const frames = path.join(opt.out, "frames"); fs.mkdirSync(frames, { recursive: true });
        pics.forEach((p, i) => {
          const b = Buffer.alloc((2 * cw + gap) * ch * 3, 0x40);
          [[p.png, 0], [p.gr, cw + gap]].forEach(([img, dx]) => {
            const c = crop(img, cx0, cy0, cw, ch);
            for (let y = 0; y < ch; y++) c.copy(b, (y * (2 * cw + gap) + dx) * 3, y * cw * 3, (y + 1) * cw * 3);
          });
          fs.writeFileSync(path.join(frames, `f${String(i).padStart(3, "0")}.png`), encodePng(2 * cw + gap, ch, b));
        });
        execFileSync(ff, ["-y", "-loglevel", "error", "-framerate", "10", "-i", path.join(frames, "f%03d.png"),
          "-pix_fmt", "yuv420p", "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2", path.join(opt.out, "side_by_side.mp4")]);
      } catch { console.error("no ffmpeg: no clip"); }
    }

    // Summary
    const agg = (name) => {
      const per = pics.map((p) => p.cmp[name]);
      const sum = per.reduce((a, r) => a + r.sum, 0), n = per.reduce((a, r) => a + r.n, 0);
      return { edgeMax: Math.max(...per.map((r) => r.edgeMax)), flatMax: Math.max(...per.map((r) => r.flatMax)),
        mean: sum / n, worstMean: Math.max(...per.map((r) => r.sum / r.n)),
        edgeMean: per.reduce((a, r) => a + r.edgeSum, 0) / Math.max(1, per.reduce((a, r) => a + r.edgeN, 0)) };
    };
    const ranges = [["0-17", 0, 17], ["18-57", 18, 57], ["58-95", 58, 95], ["96-115", 96, 115]];
    const lines = [`browser: ${version.Browser}; node ${process.version}; will-change layers ${opt.layers}`];
    {
      const h = new Float64Array(256);
      let edgeN = 0, boxSum = 0;
      for (const p of pics) { const c = p.cmp.fall; c.hist.forEach((v, i) => { h[i] += v; edgeN += v; }); boxSum += c.boxSum; }
      let acc = 0, p99 = 0, p999 = 0, over = 0;
      for (let i = 0; i < 256; i++) { acc += h[i]; if (!p99 && acc >= 0.99 * edgeN) p99 = i; if (!p999 && acc >= 0.999 * edgeN) p999 = i; if (i > 24) over += h[i]; }
      lines.push(`fall edge pixels: ${edgeN} in 116 samples (${(edgeN / 116).toFixed(0)} per sample), p99 ${p99}, p99.9 ${p999}, over 24: ${over} (${(100 * over / edgeN).toFixed(2)} percent); mean over the 320x278 box ${(boxSum / (116 * 320 * 278 * 3)).toFixed(3)}`);
    }
    const over = pics.filter((p) => p.cmp.fall.edgeMax > 24).map((p) => `${p.s.n}:${p.cmp.fall.edgeMax}@${p.cmp.fall.at}`);
    lines.push(`fall samples over 24 on edge pixels: ${over.length}${over.length ? " (" + over.slice(0, 12).join(" ") + ")" : ""}`);

    lines.push(`matrices max error: drop ${worst.drop.toExponential(2)} px, feather ${worst.feather.toExponential(2)} px, rot translation ${worst.rot.toExponential(2)}, angle ${worst.angle.toExponential(2)} deg, opacity ${worst.opacity.toExponential(2)}, shadow scale ${worst.shadow.toExponential(2)}, shadow opacity ${worst.shadowOpacity.toExponential(2)}, wordmark ${worst.wordmark.toExponential(2)}, tip/centre trace ${worst.trace.toExponential(2)} px`);
    lines.push(`mean matrix error: ${(sumErr / cnt).toExponential(2)} (drop x, feather y px, angle deg)`);
    for (const name of ["fall", "track", "wordmark", "stage"]) {
      const a = agg(name);
      lines.push(`${name}: edge max ${a.edgeMax}, flat max ${a.flatMax}, mean ${a.mean.toFixed(3)} (worst sample ${a.worstMean.toFixed(3)}), edge mean ${a.edgeMean.toFixed(2)}`);
    }
    for (const [label, a, b] of ranges) {
      const per = pics.slice(a, b + 1).map((p) => p.cmp.fall);
      const wp = pics.slice(a, b + 1).map((p) => p.cmp.wordmark);
      lines.push(`samples ${label}: fall edge max ${Math.max(...per.map((r) => r.edgeMax))}, flat max ${Math.max(...per.map((r) => r.flatMax))}, mean ${(per.reduce((s, r) => s + r.sum, 0) / per.reduce((s, r) => s + r.n, 0)).toFixed(3)}; wordmark edge max ${Math.max(...wp.map((r) => r.edgeMax))}`);
    }
    bars.forEach((b) => lines.push(`bar ${b.bar} stage ${b.stage}: track edge max ${b.cmp.track.edgeMax} flat max ${b.cmp.track.flatMax} mean ${(b.cmp.track.sum / b.cmp.track.n).toFixed(3)}; stage text edge max ${b.cmp.stage.edgeMax}`));
    lines.push(...superLines);
    const text = lines.join("\n") + "\n";
    fs.writeFileSync(path.join(opt.out, "summary.txt"), text);
    process.stdout.write(text);
    const bad = worst.drop > 0.01 || worst.feather > 0.01 || worst.angle > 0.01 || worst.rot > 0.01 || worst.trace > 0.01;
    ws.close();
    if (bad) { console.error("FAIL: a matrix differs by more than 0.01"); process.exitCode = 1; }
  } finally {
    cleanup();
    await sleep(500);
    fs.rmSync(profile, { recursive: true, force: true });
  }
}
main().catch((e) => { console.error(e); process.exit(1); });
