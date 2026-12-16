// Test of signal.js with Cloudflare TURN: a stand-in for Cloudflare's API on loopback (it checks the key id, the token and the ttl),
// then two riders join - the first while the API answers (its relays + ours, port 53 dropped), the second while it fails (ours only).
// The key id and token must never show in the service's log. Also: the relay usage the clients report adds up per month (admin view).
// node test-cf-turn.js   (starts signal.js on a free loopback port itself)
"use strict";
const http = require("http");
const { spawn } = require("child_process");
const crypto = require("crypto");
const path = require("path");
const SECRET = crypto.randomBytes(32).toString("hex"), KEY_ID = "testkey" + crypto.randomBytes(4).toString("hex"), CF_TOKEN = "cftok" + crypto.randomBytes(8).toString("hex");
const PORT = 19790 + Math.floor(Math.random() * 1000), API_PORT = PORT + 2;
const USAGE = path.join(require("os").tmpdir(), "voice-usage-test-" + PORT + ".json");
const b64u = (b) => Buffer.from(b).toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
function token(room, num) {
  const j = { room, guid: "FF0110000100000" + String(num).padStart(3, "0"), num, exp: Math.floor(Date.now() / 1000) + 600 };
  return b64u(JSON.stringify(j)) + "." + b64u(crypto.createHmac("sha256", SECRET).update(`${j.room}|${j.guid}|${j.num}|${j.exp}`).digest());
}
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

let apiMode = "ok", apiCalls = 0, apiBad = 0;
const api = http.createServer((req, res) => {
  let body = ""; req.on("data", (d) => (body += d)); req.on("end", () => {
    apiCalls++;
    let ttl = 0; try { ttl = JSON.parse(body).ttl; } catch (e) {}
    if (req.method !== "POST" || req.url !== `/v1/turn/keys/${KEY_ID}/credentials/generate-ice-servers` || req.headers.authorization !== "Bearer " + CF_TOKEN || ttl !== 43200) apiBad++;
    if (apiMode === "fail") { res.writeHead(500); return res.end("{}"); }
    res.writeHead(201, { "Content-Type": "application/json" });
    res.end(JSON.stringify({ iceServers: [{ urls: ["stun:stun.cloudflare.com:3478", "stun:stun.cloudflare.com:53", "turn:turn.cloudflare.com:3478?transport=udp",
      "turn:turn.cloudflare.com:53?transport=udp", "turn:turn.cloudflare.com:3478?transport=tcp", "turns:turn.cloudflare.com:443?transport=tcp"], username: "cfuser", credential: "cfpass" }] }));
  });
}).listen(API_PORT, "127.0.0.1");

let srvLog = "";
const srv = spawn(process.execPath, [path.join(__dirname, "signal.js"), "--port", String(PORT), "--admin-port", String(PORT + 1)], {
  env: { ...process.env, VOICE_TOKEN_SECRET: SECRET, VOICE_TURN_URLS: "turn:127.0.0.1:3478?transport=udp", VOICE_TURN_SECRET: "test-turn",
         VOICE_CF_TURN_KEY_ID: KEY_ID, VOICE_CF_TURN_TOKEN: CF_TOKEN, VOICE_CF_TURN_API: `http://127.0.0.1:${API_PORT}/v1/turn/keys`, VOICE_USAGE_FILE: USAGE },
  stdio: ["ignore", "pipe", "pipe"] });
srv.stdout.on("data", (d) => (srvLog += d)); srv.stderr.on("data", (d) => (srvLog += d));

function client() {
  const ws = new WebSocket(`ws://127.0.0.1:${PORT}/ws`), got = [];
  ws.onmessage = (e) => got.push(JSON.parse(e.data));
  return { ws, got, open: new Promise((r) => (ws.onopen = r)), send: (m) => ws.send(JSON.stringify(m)) };
}
const urlsOf = (ice) => [].concat(...ice.map((x) => [].concat(x.urls || [])));

setTimeout(async () => {
  try {
    const a = client(); await a.open;
    a.send({ type: "join", token: token("1.2.3.4:54210", 7) }); await wait(600);
    const w = a.got.find((m) => m.type === "welcome");
    ok(w && Array.isArray(w.ice), "welcome after the relay credentials were fetched");
    const cf = w && w.ice.find((x) => x.username === "cfuser"), own = w && w.ice.find((x) => /^\d+:7$/.test(x.username || ""));
    ok(apiCalls === 1 && apiBad === 0, "Cloudflare's API asked once, with the key id, the token and ttl 43200");
    ok(cf && cf.credential === "cfpass" && urlsOf([cf]).some((u) => /^turns:.*:443/.test(u)), "Cloudflare's relays in the welcome (incl. turns:443)");
    ok(w && !urlsOf(w.ice).some((u) => /:53(\?|$)/.test(u)), "port 53 dropped");
    ok(own && own.credential === crypto.createHmac("sha1", "test-turn").update(own.username).digest("base64"), "our own TURN stays as the fallback");
    apiMode = "fail";
    const b = client(); await b.open;
    b.send({ type: "join", token: token("1.2.3.4:54210", 8) }); await wait(600);
    const w2 = b.got.find((m) => m.type === "welcome");
    ok(w2 && !w2.ice.some((x) => x.username === "cfuser") && w2.ice.some((x) => /^\d+:8$/.test(x.username || "")) && urlsOf(w2.ice).some((u) => /^stun:/.test(u)),
       "API fails: STUN + our own TURN only");
    ok(a.got.some((m) => m.type === "peer-join" && m.num === 8), "the first rider hears of the second");
    const c = client(); await c.open;
    c.send({ type: "join", token: token("1.2.3.4:54210", 9) }); c.send({ type: "leave" }); await wait(600);
    ok(!c.got.some((m) => m.type === "welcome") && !a.got.some((m) => m.type === "peer-join" && m.num === 9), "leave while the credentials are fetched: never enters the room");
    ok(!srvLog.includes(CF_TOKEN) && !srvLog.includes(KEY_ID), "key id and token never in the log");
    // usage: two reports of rider 7, one absurd value (clamped)
    a.send({ type: "stat", ver: "1.0.28", name: "t", links: 1, use: { cf: 1500000, own: 2000, rs: 10, ds: 0 } });
    await wait(1100);
    a.send({ type: "stat", ver: "1.0.28", name: "t", links: 1, use: { cf: 9e12, own: 0, rs: 10, ds: 5 } });
    await wait(300);
    const st = await (await fetch(`http://127.0.0.1:${PORT + 1}/state`)).json(), u = st.usage && st.usage.thisMonth;
    ok(u && u.cf === 1500000 + 2e7 && u.own === 2000 && u.rs === 20 && u.ds === 5 && st.usage.freeGB === 1000, "usage adds up per month (absurd values clamped): " + JSON.stringify(u));
    [a, b, c].forEach((x) => x.ws.close());
  } catch (err) { console.log("FAIL exception " + err); fails++; }
  srv.kill(); await wait(500);
  // (saved every minute and on SIGTERM / SIGINT - Windows ends the process hard, so this is checked on Linux only)
  if (process.platform !== "win32") {
    try { const f = JSON.parse(require("fs").readFileSync(USAGE, "utf8")); ok(Object.values(f.months)[0].rs === 20, "usage saved to its file when the service stops"); require("fs").unlinkSync(USAGE); }
    catch (e) { ok(false, "usage file: " + e.message); }
  }
  api.close(); console.log(fails ? `${fails} FAILED` : "all passed"); process.exit(fails ? 1 : 0);
}, 700);
