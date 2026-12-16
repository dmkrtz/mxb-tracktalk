// Test of the FPV drone relay of signal.js (/fpv): node test-fpv.js (starts signal.js on a free loopback port itself)
"use strict";
const { spawn } = require("child_process");
const crypto = require("crypto");
const path = require("path");
const SECRET = crypto.randomBytes(32).toString("hex"), PORT = 19790 + Math.floor(Math.random() * 1000);
const b64u = (b) => Buffer.from(b).toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
function token(room, num, exp, guid) {
  const j = { room, guid: guid || "FF0110000100000" + String(num).padStart(3, "0"), num, exp: exp || Math.floor(Date.now() / 1000) + 600 };
  return b64u(JSON.stringify(j)) + "." + b64u(crypto.createHmac("sha256", SECRET).update(`${j.room}|${j.guid}|${j.num}|${j.exp}`).digest());
}
const srv = spawn(process.execPath, [path.join(__dirname, "signal.js"), "--port", String(PORT), "--admin-port", String(PORT + 1)], { env: { ...process.env, VOICE_TOKEN_SECRET: SECRET }, stdio: ["ignore", "pipe", "inherit"] });
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };
function client(p) {
  const ws = new WebSocket(`ws://127.0.0.1:${PORT}${p || "/fpv"}`), got = [], bin = [];
  ws.binaryType = "arraybuffer";
  ws.onmessage = (e) => { if (typeof e.data === "string") got.push(JSON.parse(e.data)); else bin.push(Buffer.from(e.data)); };
  return { ws, got, bin, open: new Promise((r) => (ws.onopen = r)), send: (m) => ws.send(JSON.stringify(m)) };
}
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
srv.stdout.once("data", async () => {
  try {
    const R = "fpv:1.2.3.4:54210";
    const a = client(), b = client(), c = client(), v = client("/ws"), x = client(), y = client();
    await Promise.all([a.open, b.open, c.open, v.open, x.open, y.open]);
    a.send({ type: "join", token: token(R, 280) }); b.send({ type: "join", token: token(R, 19) });
    c.send({ type: "join", token: token("1.2.3.4:54210", 7) });          // a voice token is no relay token
    v.send({ type: "join", token: token(R, 5) });                        // a relay token is no voice token
    x.send({ type: "join", token: token("fpv:9.9.9.9:1", 3) });          // other server
    await wait(200);
    ok(a.got[0] && a.got[0].type === "welcome" && a.got[0].you === 280, "relay welcome");
    ok(c.got[0] && c.got[0].error === "token", "voice token refused on /fpv");
    ok(v.got[0] && v.got[0].error === "token", "relay token refused on /ws");
    a.ws.send(Buffer.from([1, 2, 3, 4])); await wait(150);
    ok(b.bin.length === 1 && b.bin[0].equals(Buffer.from([280 & 255, 280 >> 8, 1, 2, 3, 4])), "packet forwarded to the others with the sender's number");
    ok(a.bin.length === 0 && x.bin.length === 0, "not echoed, not across servers");
    a.ws.send(Buffer.alloc(65, 1)); await wait(100);
    ok(b.bin.length === 1, "oversized packet dropped");
    for (let i = 0; i < 60; i++) a.ws.send(Buffer.from([9])); await wait(300);
    ok(b.bin.length <= 1 + 30, "rate limit per sender (30/s)");
    c.ws.send(Buffer.from([1])); await wait(100);
    ok(b.bin.length <= 31, "unjoined clients cannot send");
    const h = await (await fetch(`http://127.0.0.1:${PORT}/healthz`)).json();
    ok(h.fpvPeers === 3 && h.fpvRooms === 2 && h.peers === 0, "healthz counts relay peers apart from voice");
    const cr = await (await fetch(`http://127.0.0.1:${PORT}/counts`)).json();
    ok(Object.keys(cr.servers).length === 0, "/counts ignores relay rooms (not voice users)");
    // number held by another Steam ID; limit of drones per room
    y.send({ type: "join", token: token(R, 280, 0, "FF011000019999999") }); await wait(150);
    ok(y.got[0] && y.got[0].error === "number in use", "a held number is refused for another Steam ID");
    const many = []; for (let i = 0; i < 15; i++) many.push(client());
    await Promise.all(many.map((m) => m.open));
    many.forEach((m, i) => m.send({ type: "join", token: token(R, 100 + i) })); await wait(300);
    ok(many.filter((m) => m.got[0] && m.got[0].error === "full").length === 1, "room limit of 16 drones");
    b.send({ type: "leave" }); await wait(100);
    a.ws.send(Buffer.from([7])); await wait(100);
    ok(b.bin.length <= 31 && !b.bin.some((p) => p[2] === 7), "after leave nothing more arrives");
    [a, b, c, v, x, y, ...many].forEach((m) => m.ws.close());
  } catch (err) { console.log("FAIL exception " + err); fails++; }
  srv.kill(); console.log(fails ? `${fails} FAILED` : "all passed"); process.exit(fails ? 1 : 0);
});
