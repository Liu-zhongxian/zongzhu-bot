// The cardboard robot tab (web/cardboard.json): one card per module, each with its
// test firmware (flashed without touching NVS) and a serial test that talks to it.
// The serial protocol is the one in cardboard-teaching/firmware (115200, one line each):
// "?" / "PING" -> "CB_TEST id=<step> version=<v> oled=<0|1> running=<0|1> result=<r> ...";
// the calibration program answers "?" with "CB_ROBOT ..." and "mode=..." lines.
import { ESPLoader, Transport } from "./vendor/esptool-js-0.6.1/bundle.js";
import { md5 } from "./lib/md5.js";

const ESPRESSIF_USB = [{ usbVendorId: 0x303a }];
const ROBOT_COMMANDS = {
  "2": "进入校准", B: "回到默认 90°", C: "回到保存的中位", A: "水平向左 1°", D: "水平向右 1°",
  W: "俯仰向上 1°", S: "俯仰向下 1°", V: "保存为中位", "1": "返回正常运行", X: "急停", R: "恢复舵机供电",
};
const AUDIO_COMMANDS = { C: "do-mi-sol", T: "1 kHz 测试音", S: "扫频", R: "录 3 秒并回放", P: "再放一遍" };
const MODE_NAMES = { NORMAL: "正常运行", CALIBRATION: "校准模式", SELF_TEST: "自检" };
const TEST_RESULTS = {
  ready: "已连接，按本步说明操作、观察实物。", running: "正在做一轮小动作，周围别挡着。",
  complete: "这一轮做完了，舵机已断电。动作正常就算通过。", manual: "已停止，舵机已断电。",
  heartbeat: "网页没回应，固件已让舵机断电。", oled: "屏幕没应答，固件已让舵机断电。",
};

const fields = (text) => Object.fromEntries(text.trim().split(/\s+/).map((part) => part.split("=")));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function el(tag, text, className) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (className) node.className = className;
  return node;
}

function button(text, onClick, className = "secondary") {
  const b = el("button", text, className);
  b.type = "button";
  b.addEventListener("click", onClick);
  return b;
}

async function sha256(bytes) {
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

// One serial session at a time: flashing and testing share the board's only port.
let active = null;

class Card {
  constructor(step, version, root) {
    Object.assign(this, { step, version, root });
    this.robot = step.id === "robot";
    this.audio = step.id === "audio";
    this.servo = step.id.startsWith("servo_");
    this.session = null;
    this.status = el("p", "", "notice");
    this.status.hidden = true;
    this.bar = el("progress");
    this.bar.max = 100;
    this.bar.hidden = true;
    this.flashButton = button("刷入本步程序", () => this.flash(), "primary");
    this.connectButton = button("连接测试", () => this.connect(null));
    this.disconnectButton = button("断开", () => this.disconnect("已断开。"));
    const row = el("div", undefined, "row");
    row.append(this.flashButton, this.connectButton, this.disconnectButton);
    this.controls = el("div", undefined, "row test-controls");
    root.append(row, this.bar, this.status, this.controls);
    this.render();
  }

  show(message, kind = "") {
    this.status.hidden = !message;
    this.status.textContent = message;
    this.status.className = `notice ${kind}`;
  }

  get matched() { return !!this.session?.matched; }

  render() {
    const busy = active && active !== this;
    this.flashButton.disabled = busy || !!this.session || this.flashing;
    this.connectButton.disabled = busy || !!this.session || this.flashing;
    this.disconnectButton.hidden = !this.session;
    const s = this.session;
    const ready = this.matched && !s.closing;
    const controls = [];
    if (this.servo && ready) {
      controls.push(button("开始测试", () => this.send(`START ${this.step.id}`), "primary"));
      controls.push(button("停止", () => this.send("STOP")));
    }
    if (this.audio && ready) {
      for (const [cmd, label] of Object.entries(AUDIO_COMMANDS)) controls.push(button(label, () => this.send(cmd)));
      const volume = el("label", "音量 ");
      const range = el("input");
      Object.assign(range, { type: "range", min: 0, max: 100, step: 10, value: s.volume ?? 40 });
      range.addEventListener("change", () => this.send(`V${range.value}`));
      volume.append(range);
      controls.push(volume);
    }
    if (this.robot && ready) {
      const calibrating = s.mode === "CALIBRATION";
      for (const [cmd, label] of Object.entries(ROBOT_COMMANDS)) {
        const b = button(label, () => this.send(cmd), cmd === "X" ? "secondary danger" : "secondary");
        const needsCalibration = "BCADWSV".includes(cmd);
        b.disabled = (needsCalibration && (!calibrating || s.stopped)) || (cmd === "B" && !s.defaultCenter)
          || (cmd === "2" && calibrating) || (cmd === "1" && (!calibrating || s.stopped));
        controls.push(b);
      }
    }
    this.controls.replaceChildren(...controls);
    this.controls.hidden = !controls.length;
  }

  // ---------- flashing (bootloader, partition table, boot_app0, app; NVS stays) ----------

  async flash() {
    if (active) {
      this.show("另一张卡片正在用串口：先点那张卡片的\"断开\"。", "error");
      return;
    }
    let port;
    this.show("在弹出的窗口里选开发板的串口（USB JTAG/serial debug unit），点\"连接\"。没弹窗：确认用的是 Chrome 或 Edge，数据线插在丝印 USB 的口。");
    try {
      port = await navigator.serial.requestPort({ filters: ESPRESSIF_USB });
    } catch (error) {
      if (error?.name === "NotFoundError") this.show("没选串口。插好板子再点一次。");
      else this.show(`选不了串口：${error.message}`, "error");
      return;
    }
    active = this;
    this.flashing = true;
    renderAll();
    const transport = new Transport(port, false);
    const progress = (label, value) => {
      this.show(label);
      this.bar.hidden = value === undefined;
      if (value !== undefined) this.bar.value = value;
    };
    try {
      progress("正在连接板子…");
      const loader = new ESPLoader({ transport, baudrate: 921600, terminal: { clean() {}, writeLine() {}, write() {} } });
      const chip = await loader.main();
      if (!chip.startsWith("ESP32-S3")) throw new Error(`这是 ${chip}，小纸壳机器人用的是 ESP32-S3`);
      const base = `firmware/cardboard-teaching/${this.step.dir}/`;
      const manifest = await (await fetch(base + "manifest.json", { cache: "no-cache" })).json();
      const files = [];
      for (const part of manifest.parts) {
        progress(`下载 ${part.file}`, 0);
        const data = new Uint8Array(await (await fetch(base + part.file, { cache: "no-cache" })).arrayBuffer());
        if ((await sha256(data)) !== part.sha256) throw new Error(`${part.file} 校验失败，请刷新页面重试`);
        files.push({ data, address: part.offset });
      }
      await loader.writeFlash({
        fileArray: files, flashMode: "keep", flashFreq: "keep", flashSize: "keep",
        eraseAll: false, compress: true, calculateMD5Hash: md5,
        reportProgress: (i, written, total) => progress(`写入第 ${i + 1}/${files.length} 段`, 100 * (i + written / total) / files.length),
      });
      await transport.disconnect();
      this.bar.hidden = true;
      this.flashing = false;
      active = null;
      // Reset into the new program and test it on the same port.
      await this.connect(port, true);
    } catch (error) {
      try { await transport.disconnect(); } catch { /* closed */ }
      this.bar.hidden = true;
      this.show(`刷入失败：${error?.message || error}。拔插一下 USB 再点一次。`, "error");
    } finally {
      this.flashing = false;
      if (active === this && !this.session) active = null;
      renderAll();
    }
  }

  // ---------- serial test ----------

  async connect(port, reset = false) {
    if (active && active !== this) {
      this.show("另一张卡片正在用串口：先点那张卡片的\"断开\"。", "error");
      return;
    }
    if (!port) this.show("在弹出的窗口里选开发板的串口（USB JTAG/serial debug unit），点\"连接\"。");
    try {
      port ??= await navigator.serial.requestPort({ filters: ESPRESSIF_USB });
    } catch (error) {
      if (error?.name === "NotFoundError") this.show("没选串口。插好板子再点一次。");
      else this.show(`选不了串口：${error.message}`, "error");
      return;
    }
    active = this;
    const s = { port, matched: false, closing: false, lastSeen: 0, mode: "", writes: Promise.resolve() };
    this.session = s;
    renderAll();
    try {
      await port.open({ baudRate: 115200 });
      if (reset) {
        await port.setSignals({ dataTerminalReady: false, requestToSend: true });
        await sleep(100);
        await port.setSignals({ requestToSend: false });
        this.show("刷好了，板子重启中，正在连接测试…", "ok");
      } else this.show("正在找本步程序…");
      s.writer = port.writable.getWriter();
      s.reader = port.readable.getReader();
      s.readTask = this.read(s);
      const deadline = Date.now() + (reset ? 8000 : 4000);
      while (!s.matched && !s.closing && Date.now() < deadline) {
        await this.send("?");
        await sleep(600);
      }
      if (s.closing) return;
      if (!s.matched) {
        throw new Error(s.mismatch || (this.robot
          ? "没读到舵机校准程序：先点\"刷入本步程序\"。"
          : "没读到本步的测试程序：先点\"刷入本步程序\"。"));
      }
      s.timer = setInterval(() => {
        if (Date.now() - s.lastSeen > (this.audio ? 9000 : 2200)) {
          void this.disconnect("板子没回应了：检查 USB 线和供电。舵机程序会自己停下。", "error");
        } else void this.send(this.robot ? "?" : "PING");
      }, 500);
    } catch (error) {
      await this.disconnect(error?.message || String(error), "error");
    }
  }

  send(line) {
    const s = this.session;
    if (!s?.writer || s.closing) return Promise.resolve();
    s.writes = s.writes.then(() => s.writer.write(new TextEncoder().encode(line + "\n"))).catch(() => {});
    if (this.robot && line !== "?") s.writes = s.writes.then(() => sleep(120)).then(() => this.send("?"));
    return s.writes;
  }

  async read(s) {
    const decoder = new TextDecoder();
    let buffer = "";
    try {
      for (;;) {
        const { value, done } = await s.reader.read();
        if (done) break;
        buffer += decoder.decode(value, { stream: true });
        const lines = buffer.split("\n");
        buffer = lines.pop().slice(-1024);
        for (const line of lines) this.line(s, line.trim());
      }
    } catch { /* port closed or unplugged */ }
    if (!s.closing) void this.disconnect("串口断开了，重新连接试试。", "error");
  }

  line(s, line) {
    if (s.closing) return;
    if (line.startsWith("CB_TEST ")) {
      const f = fields(line.slice(8));
      if (f.id !== this.step.id || f.version !== this.version) {
        s.mismatch = `板子上是别的程序（${f.id} ${f.version}），先点"刷入本步程序"。`;
        return;
      }
      s.matched = true;
      s.lastSeen = Date.now();
      if (this.audio) {
        s.volume = Number(f.volume);
        this.show(f.mic === "no_data"
          ? "麦克风没有数据：检查 WS→GPIO1、SCK→GPIO2、SD→GPIO42，L/R 要接 GND。"
          : `音频测试程序已连接。麦克风 ${f.mic_db} dB（说话时应明显变大）。`, f.mic === "no_data" ? "error" : "ok");
      } else if (f.oled !== "1") {
        this.show("屏幕没应答：回第 01 步查屏幕的线，恢复供电后再点\"刷入本步程序\"。", "error");
      } else {
        const chip = f.oled_chip ? `（屏幕芯片 ${f.oled_chip.toUpperCase()}）` : "";
        this.show((TEST_RESULTS[f.result] || "已连接，按本步说明观察实物。") + chip, f.result === "heartbeat" ? "error" : "ok");
      }
    } else if (line.startsWith("CB_ROBOT ")) {
      const f = fields(line.slice(9));
      if (f.version !== this.version) {
        s.mismatch = `校准程序版本是 ${f.version}，要 ${this.version}：重新"刷入本步程序"。`;
        return;
      }
      s.matched = true;
      s.lastSeen = Date.now();
      s.defaultCenter = f.caps === "default_center";
      if (f.mode) s.mode = f.mode;
    } else if (line.startsWith("mode=") && this.robot) {
      const f = fields(line);
      const [pan, panTarget] = (f.pan || "/").split("/");
      const [tilt, tiltTarget] = (f.tilt || "/").split("/");
      s.mode = f.mode || s.mode;
      s.stopped = f.stop === "active";
      s.lastSeen = Date.now();
      const angles = pan ? `；水平 ${pan}°→${panTarget}°，俯仰 ${tilt}°→${tiltTarget}°` : "";
      const drive = s.stopped ? "；已急停" : f.servos === "enabled" ? "；舵机通电" : "；舵机没通电";
      this.show(`${MODE_NAMES[s.mode] || s.mode}${angles}${drive}${f.config === "NVS" ? "；中位：已保存的" : "；中位：默认 90°"}`, s.stopped ? "warn" : "ok");
    } else if (line.startsWith("SERVO_ERROR")) {
      this.show("没开始：先确认屏幕正常，再重新连接。", "error");
    } else if (line.startsWith("AUDIO_ERROR")) {
      this.show(line.includes("no_recording") ? "还没录过音，先点\"录 3 秒并回放\"。" : `音频出错：${line}`, "error");
    } else if (line.startsWith("AUDIO_REC start")) {
      this.show("正在录 3 秒，对着麦克风说话…", "ok");
    } else return;
    this.render();
  }

  async disconnect(message, kind = "") {
    const s = this.session;
    if (!s || s.closing) return;
    s.closing = true;
    clearInterval(s.timer);
    try {
      // Servo tests stop on STOP; the calibration program keeps running as it is.
      if (s.matched && !this.robot) await Promise.race([s.writer.write(new TextEncoder().encode("STOP\n")), sleep(500)]);
    } catch { /* closed */ }
    try { await s.reader?.cancel(); } catch { /* closed */ }
    await s.readTask;
    try { s.writer?.releaseLock(); } catch { /* released */ }
    try { await s.port.close(); } catch { /* closed */ }
    this.session = null;
    if (active === this) active = null;
    this.show(message, kind);
    renderAll();
  }
}

const cards = [];
function renderAll() { for (const card of cards) card.render(); }

function list(items, tag = "ul") {
  const node = el(tag, undefined, "howto");
  for (const item of items) node.append(el("li", item));
  return node;
}

export function renderCardboard({ version, steps }, container) {
  const serial = "serial" in navigator;
  container.replaceChildren(...steps.map((step, i) => {
    const card = el("section", undefined, "step");
    card.id = `cardboard-${step.id}`;
    const h2 = el("h2");
    h2.append(el("span", String(i + 1).padStart(2, "0"), "num"), step.title);
    card.append(h2, el("p", step.need));
    if (step.wires.length) {
      const wires = el("dl", undefined, "facts wires");
      for (const [from, to] of step.wires) wires.append(el("dt", from), el("dd", to));
      card.append(wires);
    }
    for (const [src, caption] of step.images) {
      const figure = el("figure", undefined, "photo");
      const img = el("img");
      Object.assign(img, { src: `assets/cardboard/${src}`, alt: caption, loading: "lazy" });
      figure.append(img, el("figcaption", caption));
      card.append(figure);
    }
    card.append(el("h3", "刷入和测试"));
    if (serial) cards.push(new Card(step, version, card));
    else card.append(el("p", "这个浏览器不能用网页串口：用电脑上的 Chrome 或 Edge 打开本页。", "notice error"));
    card.append(el("p", step.test), list(step.actions, "ol"), el("p", `通过：${step.passed}`));
    const problems = el("details");
    problems.append(el("summary", "不对的话"), list(step.problems));
    card.append(problems);
    return card;
  }));
  addEventListener("beforeunload", (event) => { if (active?.flashing) event.preventDefault(); });
}
