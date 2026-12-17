// Test of signal.js abuse limits and the central off switch (own throw-away instance).  node test-abuse.js
"use strict";
const { spawn } = require("child_process"), crypto = require("crypto"), path = require("path"), fs = require("fs"), os = require("os");
const SECRET = crypto.randomBytes(32).toString("hex"), PORT = 21000 + Math.floor(Math.random() * 1000);
const FLAG = path.join(os.tmpdir(), "vd-" + PORT + ".txt");
const b64u = (b) => Buffer.from(b).toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
function token(room, num) { const j = { room, guid: "FF" + String(num).padStart(16, "0"), num, exp: Math.floor(Date.now() / 1000) + 600 };
  return b64u(JSON.stringify(j)) + "." + b64u(crypto.createHmac("sha256", SECRET).update(`${j.room}|${j.guid}|${j.num}|${j.exp}`).digest()); }
const srv = spawn(process.execPath, [path.join(__dirname, "signal.js"), "--port", String(PORT), "--admin-port", String(PORT + 1)],
  { env: { ...process.env, VOICE_TOKEN_SECRET: SECRET, VOICE_DISABLED_FILE: FLAG, VOICE_MAX_PER_IP: "5", VOICE_MAX_ROOMS: "3", VOICE_USAGE_FILE: path.join(os.tmpdir(), "vu-" + PORT + ".json") }, stdio: ["ignore", "pipe", "inherit"] });
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
function client() { const ws = new WebSocket(`ws://127.0.0.1:${PORT}/ws`), got = []; let closed = false;
  ws.onmessage = (e) => got.push(JSON.parse(e.data)); ws.onclose = () => (closed = true);
  return { ws, got, open: new Promise((r) => { ws.onopen = r; ws.onerror = () => r(); }), send: (m) => ws.send(JSON.stringify(m)), get closed() { return closed; } }; }
srv.stdout.once("data", async () => {
  try {
    const many = Array.from({ length: 8 }, client); await wait(500);
    ok(many.filter((c) => c.ws.readyState === 1).length === 5, "per-IP connection limit (5 of 8 open)");
    many.forEach((c) => c.ws.close()); await wait(300);
    const r = [1, 2, 3, 4].map(() => client()); await Promise.all(r.map((c) => c.open));
    r.forEach((c, i) => c.send({ type: "join", token: token(`10.0.0.${i}:1000`, i + 1) })); await wait(500);
    ok(r.slice(0, 3).every((c) => c.got.some((m) => m.type === "welcome")) && r[3].got.some((m) => m.error === "full"), "room limit: 4th new room refused");
    fs.writeFileSync(FLAG, "Voice is off - abuse.\nsecond line"); await wait(10500);
    ok(r[0].got.some((m) => m.error === "disabled" && m.message === "Voice is off - abuse."), "off switch: connected riders told and disconnected");
    const d = client(); await d.open; d.send({ type: "join", token: token("10.0.0.0:1000", 9) }); await wait(300);
    ok(d.got.some((m) => m.error === "disabled" && /abuse/.test(m.message)), "off switch: new joins refused with the message");
    fs.unlinkSync(FLAG); await wait(5600);
    const e = client(); await e.open; e.send({ type: "join", token: token("10.0.0.0:1000", 9) }); await wait(400);
    ok(e.got.some((m) => m.type === "welcome"), "switch removed: joins work again");
    const idle = client(); await idle.open; await wait(21000);   // (checked every 5 s, 15 s without a token)
    ok(idle.closed, "connection without a token dropped after 15 s");
  } catch (x) { console.log("FAIL exception", x); fails++; }
  srv.kill(); try { fs.unlinkSync(FLAG); } catch (x) {} console.log(fails ? "FAILED" : "all passed"); process.exit(fails ? 1 : 0);
});
