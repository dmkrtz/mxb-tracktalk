const http = require("http");
// Test of signal.js with a throw-away secret: two riders in one room, signal relay, wrong / expired token, other room, leave.
// node test-signal.js   (starts signal.js on a free loopback port itself)
"use strict";
const { spawn } = require("child_process");
const crypto = require("crypto");
const path = require("path");
const SECRET = crypto.randomBytes(32).toString("hex"), PORT = 18790 + Math.floor(Math.random() * 1000);
const b64u = (b) => Buffer.from(b).toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
function token(room, num, exp, secret, guid) {
  const j = { room, guid: guid || "FF0110000100000" + String(num).padStart(3, "0"), num, exp: exp || Math.floor(Date.now() / 1000) + 600 };
  return b64u(JSON.stringify(j)) + "." + b64u(crypto.createHmac("sha256", secret || SECRET).update(`${j.room}|${j.guid}|${j.num}|${j.exp}`).digest());
}
const srv = spawn(process.execPath, [path.join(__dirname, "signal.js"), "--port", String(PORT), "--admin-port", String(PORT + 1)], { env: { ...process.env, VOICE_TOKEN_SECRET: SECRET, VOICE_TURN_URLS: "turn:127.0.0.1:3478?transport=udp", VOICE_TURN_SECRET: "test-turn" }, stdio: ["ignore", "pipe", "inherit"] });
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };
function client() {
  const ws = new WebSocket(`ws://127.0.0.1:${PORT}/ws`), got = [];
  ws.onmessage = (e) => got.push(JSON.parse(e.data));
  return { ws, got, open: new Promise((r) => (ws.onopen = r)), send: (m) => ws.send(JSON.stringify(m)) };
}
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
srv.stdout.once("data", async () => {
  try {
    const a = client(), b = client(), c = client(), d = client(), e = client();
    await Promise.all([a.open, b.open, c.open, d.open, e.open]);
    a.send({ type: "join", token: token("1.2.3.4:54210", 280) }); await wait(150);
    b.send({ type: "join", token: token("1.2.3.4:54210", 19) }); await wait(150);
    c.send({ type: "join", token: token("1.2.3.4:54210", 7, 0, "wrong secret") });
    d.send({ type: "join", token: token("1.2.3.4:54210", 8, Math.floor(Date.now() / 1000) - 5) });
    e.send({ type: "join", token: token("9.9.9.9:1000", 5) }); await wait(150);
    ok(a.got[0] && a.got[0].type === "welcome" && a.got[0].you === 280 && a.got[0].peers.length === 0, "first rider: welcome, empty room");
    ok(b.got[0] && b.got[0].type === "welcome" && b.got[0].peers.join() === "280", "second rider: welcome with #280");
{ const cr = await new Promise((res) => http.get(`http://127.0.0.1:${PORT}/counts`, (r) => { let d = ""; r.on("data", (x) => d += x); r.on("end", () => res(JSON.parse(d))); }));
  ok(cr && cr.servers && Object.values(cr.servers).includes(2) && JSON.stringify(cr).indexOf("guid") < 0, "/counts: 2 riders in the room, numbers only"); }
{ const ice = a.got[0] && a.got[0].ice, t = ice && ice[1], u = t && t.username;
  ok(Array.isArray(ice) && ice[0].urls.length && u && /^\d+:280$/.test(u) && t.credential === require("crypto").createHmac("sha1", "test-turn").update(u).digest("base64"), "welcome carries STUN + TURN with REST credentials"); }
    ok(a.got.some((m) => m.type === "peer-join" && m.num === 19), "first rider hears of #19");
    ok(c.got[0] && c.got[0].error === "token", "wrong secret refused");
    ok(d.got[0] && d.got[0].error === "expired", "expired token refused");
    ok(e.got[0] && e.got[0].peers.length === 0 && !a.got.some((m) => m.num === 5), "other server = other room");
    b.send({ type: "signal", to: 280, data: { sdp: { type: "offer", sdp: "x" } } }); await wait(150);
    ok(a.got.some((m) => m.type === "signal" && m.from === 19 && m.data.sdp.type === "offer"), "signal relayed with the sender's number");
    e.send({ type: "signal", to: 280, data: { x: 1 } }); await wait(150);
    ok(!a.got.some((m) => m.type === "signal" && m.from === 5), "no signals across rooms");
    b.send({ type: "refresh", token: token("1.2.3.4:54210", 19) }); b.send({ type: "refresh", token: token("1.2.3.4:54210", 20) }); await wait(150);
    ok(b.got.filter((m) => m.type === "error").length === 1, "refresh: same rider ok, other rider refused");
    b.send({ type: "leave" }); await wait(150);
    ok(a.got.some((m) => m.type === "peer-leave" && m.num === 19), "leave announced");
    const h = await (await fetch(`http://127.0.0.1:${PORT}/healthz`)).json();
    ok(h.ok && h.rooms === 2 && h.peers === 2, "healthz counts rooms and riders");
    // a race number held by another rider: refused, the rider stays; the same rider again (same Steam ID): takes it over
    const f = client(), g = client(); await Promise.all([f.open, g.open]);
    f.send({ type: "join", token: token("1.2.3.4:54210", 280, 0, null, "FF011000019999999") }); await wait(150);
    ok(f.got[0] && f.got[0].error === "number in use" && !a.got.some((m) => m.type === "error"), "another Steam ID cannot take a held number");
    g.send({ type: "join", token: token("1.2.3.4:54210", 280) }); await wait(150);
    ok(g.got[0] && g.got[0].type === "welcome" && a.got.some((m) => m.type === "error" && m.error === "replaced"), "the same rider takes his number back (rejoin)");
    f.ws.close(); g.ws.close();
    [a, b, c, d, e].forEach((x) => x.ws.close());
  } catch (err) { console.log("FAIL exception " + err); fails++; }
  srv.kill(); console.log(fails ? `${fails} FAILED` : "all passed"); process.exit(fails ? 1 : 0);
});
