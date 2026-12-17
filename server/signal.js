// MXB-UI Proximity Voice - signalling service (Node, no packages). Introduces the players of one MX Bikes server to each
// other so their WebRTC connections can start; the sound itself never passes here.
// Rooms: a room is a game server (ip:port). Entry only with a room token of servers.mxb-mods.com (presence heartbeat):
//   token = base64url(JSON {"room","guid","num","exp"}) + "." + base64url(HMAC-SHA256(secret, "room|guid|num|exp")) - "guid" may be
//   empty or missing (signed as ""). Race number, name and Steam ID are shown in the admin view (abuse reports), memory only
// The secret comes from the environment (VOICE_TOKEN_SECRET; Start-VoiceSignal.ps1 reads it from the DPAPI file) - never
// logged. Logs carry no tokens, GUIDs or names.
// Messages (JSON text frames):
//   client -> {"type":"join","token"}            server -> {"type":"welcome","you":num,"peers":[num,...],"ice":[RTCIceServer,...]}
//   client -> {"type":"refresh","token"}         (a newer token of the same room/rider; keeps the connection valid)
//   client -> {"type":"signal","to":num,"data"}  server -> to that peer {"type":"signal","from":num,"data"}
//   client -> {"type":"leave"}                   server -> others {"type":"peer-join","num"} / {"type":"peer-leave","num"}
//   client -> {"type":"stat","ver","name","mic","tx","mode","range","links","rtt","loss","relay","direct","filter","use"}  on change, else ~10 s; admin view
// Admin view (see who is connected where, for debugging - never any sound, it does not pass here):
//   https://voice.mxb-mods.com/ (password login, scrypt hash from VOICE_ADMIN_HASH - set by the operator; session cookie,
//   login attempts limited) and http://127.0.0.1:8792/ (localhost only,
//   no login), /state = JSON. Rooms with the server's name
//   (servers.mxb-mods.com list), riders with their last status, the last 300 events. Memory only (except anonymous usage sums, see VOICE_USAGE_FILE).
//   server -> {"type":"error","error":"token"|"expired"|"full"|"rate"|"proto"}
// Relays (TURN): Cloudflare Realtime TURN (VOICE_CF_TURN_KEY_ID + VOICE_CF_TURN_TOKEN) and / or our own (VOICE_TURN_URLS + VOICE_TURN_SECRET),
//   see iceFor below.
// Abuse protection: connections limited in total (VOICE_MAX_CONNS) and per IP (VOICE_MAX_PER_IP), rooms (VOICE_MAX_ROOMS), a connection
//   without a room token is dropped after 15 s, a reader that does not read is dropped. Central off switch: create voice-disabled.txt next
//   to this file (or VOICE_DISABLED_FILE) - joins are refused and everybody is disconnected with error "disabled" + the first line as "message";
//   delete the file to switch voice on again (checked every 5 s, no restart). TURN credentials are valid 4 h.
// Usage: node signal.js [--port 8791] [--host 127.0.0.1]     GET /healthz -> {"ok":true,"rooms":n,"peers":m}
//   GET /counts -> {"updated":unix,"servers":{"ip:port":n}} (connected riders per game server - numbers only, public)
"use strict";
const http = require("http");
const crypto = require("crypto");

const args = process.argv.slice(2);
const arg = (k, d) => { const i = args.indexOf(k); return i >= 0 && args[i + 1] ? args[i + 1] : d; };
const PORT = parseInt(arg("--port", process.env.VOICE_PORT || "8791"), 10);
const HOST = arg("--host", "127.0.0.1");
const SECRET = process.env.VOICE_TOKEN_SECRET || "";
if (!SECRET) { console.error("VOICE_TOKEN_SECRET is not set"); process.exit(2); }
delete process.env.VOICE_TOKEN_SECRET;   // (not passed on to anything else)
const ADMIN_HASH = process.env.VOICE_ADMIN_HASH || ""; delete process.env.VOICE_ADMIN_HASH;

// Abuse limits (all env-tunable): connections in total / per IP, rooms in total, seconds a connection may stay without a room token
const MAX_CONNS = parseInt(process.env.VOICE_MAX_CONNS || "3000", 10), MAX_PER_IP = parseInt(process.env.VOICE_MAX_PER_IP || "40", 10);
const MAX_ROOMS = parseInt(process.env.VOICE_MAX_ROOMS || "600", 10), JOIN_TIMEOUT_MS = 15000, MAX_BUFFERED = 2 * 1024 * 1024;
// Central off switch for everybody: the file voice-disabled.txt next to this file (or VOICE_DISABLED_FILE) exists -> joins are refused with
// {"type":"error","error":"disabled","message":<first line>} and everybody connected is told and disconnected (checked every 5 s)
const DISABLED_FILE = process.env.VOICE_DISABLED_FILE || require("path").join(__dirname, "voice-disabled.txt");
let disabledMsg = null, disabledAt = 0;
function disabled() {
  if (Date.now() - disabledAt < 5000) return disabledMsg;
  disabledAt = Date.now();
  try { disabledMsg = (require("fs").readFileSync(DISABLED_FILE, "utf8").split(/\r?\n/)[0].trim() || "Voice chat is switched off for now.").slice(0, 200); }
  catch (e) { disabledMsg = null; }
  return disabledMsg;
}
const MAX_ROOM = 64, MAX_MSG = 16384, MAX_RATE = 60;   // peers per room, bytes per message, messages per second
const ADMIN_PORT = parseInt(arg("--admin-port", process.env.VOICE_ADMIN_PORT || "8792"), 10);
// ICE servers for the clients (in "welcome"): STUN always; TURN when VOICE_TURN_URLS (comma separated, e.g.
// "turn:turn.example:3478?transport=udp,turn:turn.example:3478?transport=tcp") and VOICE_TURN_SECRET are set - short-lived
// credentials per rider (the "TURN REST API" of coturn & co: username "<expiry>:<num>", password base64(HMAC-SHA1(secret, username)))
const STUN = (process.env.VOICE_STUN || "stun:stun.cloudflare.com:3478").split(",").map((s) => s.trim()).filter(Boolean);
const TURN_URLS = (process.env.VOICE_TURN_URLS || "").split(",").map((s) => s.trim()).filter(Boolean);
const TURN_SECRET = process.env.VOICE_TURN_SECRET || ""; delete process.env.VOICE_TURN_SECRET;
// Cloudflare Realtime TURN (anycast - the nearest edge) when VOICE_CF_TURN_KEY_ID and VOICE_CF_TURN_TOKEN are set: credentials per rider
// from Cloudflare's API (STUN + TURN, also turns:443); our own TURN above stays in the list as a fallback, and is the only relay when the
// API call fails. The clients use only relays unless the rider allows direct connections (TrackTalk 1.0.28+), so nobody sees a rider's
// IP address. The key id and token are read once and removed from the environment; they are never logged.
const CF_KEY_ID = process.env.VOICE_CF_TURN_KEY_ID || "", CF_TOKEN = process.env.VOICE_CF_TURN_TOKEN || "";
delete process.env.VOICE_CF_TURN_KEY_ID; delete process.env.VOICE_CF_TURN_TOKEN;
const CF_TTL = 4 * 3600, CF_API = process.env.VOICE_CF_TURN_API || "https://rtc.live.cloudflare.com/v1/turn/keys";   // (the API base: tests point it elsewhere)
let cfFails = 0;
async function cfIce() {
  if (!CF_KEY_ID || !CF_TOKEN) return null;
  try {
    const r = await fetch(`${CF_API}/${encodeURIComponent(CF_KEY_ID)}/credentials/generate-ice-servers`, {
      method: "POST", headers: { Authorization: "Bearer " + CF_TOKEN, "Content-Type": "application/json" },
      body: JSON.stringify({ ttl: CF_TTL }), signal: AbortSignal.timeout(4000) });
    if (!r.ok) { if (cfFails++ % 20 === 0) log(`cloudflare turn: http ${r.status} - our own TURN only`); return null; }
    const j = await r.json();
    const list = (Array.isArray(j.iceServers) ? j.iceServers : j.iceServers ? [j.iceServers] : [])
      // (port 53 is blocked by browsers and only makes the gathering wait - Cloudflare's own advice)
      .map((x) => ({ ...x, urls: [].concat(x.urls || []).filter((u) => !/:53(\?|$)/.test(String(u))) }))
      .filter((x) => x.urls.length);
    if (!list.length) { if (cfFails++ % 20 === 0) log("cloudflare turn: no servers in the answer - our own TURN only"); return null; }
    if (cfFails) { log("cloudflare turn: working again"); cfFails = 0; }
    return list;
  } catch (e) { if (cfFails++ % 20 === 0) log(`cloudflare turn: ${e.name} - our own TURN only`); return null; }
}
function ownTurn(num) {
  if (!TURN_URLS.length || !TURN_SECRET) return null;
  const username = `${Math.floor(Date.now() / 1000) + 4 * 3600}:${num}`;
  return { urls: TURN_URLS, username, credential: crypto.createHmac("sha1", TURN_SECRET).update(username).digest("base64") };
}
async function iceFor(num) {
  const cf = await cfIce(), own = ownTurn(num);
  const ice = cf ? cf.slice() : [{ urls: STUN }];
  if (own) ice.push(own);
  return ice;
}
// Relay usage per month and day (the admin view: Cloudflare's TURN allowance - 1000 GB a month free): the clients (TrackTalk 1.0.28+)
// report what went through their own relay since their last status (bytes Cloudflare / our own TURN, link seconds relayed / direct).
// Only these sums are kept - no rider, room or address - in VOICE_USAGE_FILE (default: voice-usage.json next to this file).
const USAGE_FILE = process.env.VOICE_USAGE_FILE || require("path").join(__dirname, "voice-usage.json");
let usage = { months: {}, days: {} }, usageDirty = false, usageWarned = false;
try { const u = JSON.parse(require("fs").readFileSync(USAGE_FILE, "utf8")); if (u && u.months && u.days) usage = u; } catch (e) {}
function usageAdd(u) {
  const n = (v, hi) => (Number.isFinite(v) && v > 0 ? Math.min(v, hi) : 0);
  const add = { cf: n(u.cf, 2e7), own: n(u.own, 2e7), rs: n(u.rs, 64 * 120), ds: n(u.ds, 64 * 120) };
  if (!add.cf && !add.own && !add.rs && !add.ds) return;
  const d = new Date().toISOString().slice(0, 10), m = d.slice(0, 7);
  for (const [tab, key] of [[usage.months, m], [usage.days, d]]) {
    const t = tab[key] || (tab[key] = { cf: 0, own: 0, rs: 0, ds: 0 });
    for (const k of Object.keys(add)) t[k] += add[k];
  }
  usageDirty = true;
}
function usageSave() {
  if (!usageDirty) return; usageDirty = false;
  const keep = (tab, n) => Object.keys(tab).sort().slice(0, -n).forEach((k) => delete tab[k]);
  keep(usage.months, 24); keep(usage.days, 62);
  try { require("fs").writeFileSync(USAGE_FILE + ".tmp", JSON.stringify(usage)); require("fs").renameSync(USAGE_FILE + ".tmp", USAGE_FILE); usageWarned = false; }
  catch (e) { if (!usageWarned) { usageWarned = true; log(`usage: cannot write ${USAGE_FILE} (${e.code || e.name})`); } }
}
setInterval(usageSave, 60000);
for (const sig of ["SIGTERM", "SIGINT"]) process.on(sig, () => { usageSave(); process.exit(0); });
const events = [];   // admin view: [{t, room, num, ev, info}] - the last 300
function event(room, num, ev, info) { events.push({ t: Date.now(), room: room || "", num: num, ev: ev, info: info || "" }); if (events.length > 300) events.shift(); }
const log = (...a) => console.log(new Date().toISOString(), ...a);

function b64u(buf) { return Buffer.from(buf).toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, ""); }
function unb64u(s) { return Buffer.from(String(s).replace(/-/g, "+").replace(/_/g, "/"), "base64"); }
function verify(token) {
  if (typeof token !== "string" || token.length > 2048) return { error: "token" };
  const [p, sig] = token.split(".");
  if (!p || !sig) return { error: "token" };
  let j; try { j = JSON.parse(unb64u(p).toString("utf8")); } catch (e) { return { error: "token" }; }
  if (!j || typeof j.room !== "string" || (j.guid !== undefined && typeof j.guid !== "string") || !Number.isInteger(j.num) || !Number.isInteger(j.exp)) return { error: "token" };
  const want = crypto.createHmac("sha256", SECRET).update(`${j.room}|${j.guid || ""}|${j.num}|${j.exp}`).digest();
  const got = unb64u(sig);
  if (got.length !== want.length || !crypto.timingSafeEqual(got, want)) return { error: "token" };
  if (j.exp <= Math.floor(Date.now() / 1000)) return { error: "expired" };
  return { room: j.room, guid: j.guid || "", num: j.num, exp: j.exp };
}

// ---------------------------------------------------------------- minimal WebSocket (RFC 6455, text frames)
function frame(text) {
  const d = Buffer.from(text, "utf8"); let h;
  if (d.length < 126) { h = Buffer.alloc(2); h[1] = d.length; }
  else if (d.length < 65536) { h = Buffer.alloc(4); h[1] = 126; h.writeUInt16BE(d.length, 2); }
  else { h = Buffer.alloc(10); h[1] = 127; h.writeBigUInt64BE(BigInt(d.length), 2); }
  h[0] = 0x81; return Buffer.concat([h, d]);
}
function ctrl(op, payload) { const p = (payload || Buffer.alloc(0)).subarray(0, 125); return Buffer.concat([Buffer.from([0x80 | op, p.length]), p]); }

const rooms = new Map();   // room -> Map(num -> conn)
let nextId = 1;
function roomSend(room, exceptNum, obj) { const r = rooms.get(room); if (!r) return; const f = frame(JSON.stringify(obj)); for (const [n, c] of r) if (n !== exceptNum) c.raw(f); }
function leave(c) {
  if (!c.room) return;
  const r = rooms.get(c.room);
  if (r && r.get(c.num) === c) { r.delete(c.num); roomSend(c.room, c.num, { type: "peer-leave", num: c.num }); if (!r.size) rooms.delete(c.room); event(c.room, c.num, "leave"); }
  c.room = null;
}
function onMessage(c, text) {
  let m; try { m = JSON.parse(text); } catch (e) { return c.err("proto"); }
  if (!m || typeof m.type !== "string") return c.err("proto");
  if (m.type === "join" || m.type === "refresh") {
    const v = verify(m.token);
    if (v.error) { event(c.room, c.num, "refused", v.error); return c.err(v.error); }
    if (m.type === "refresh") { if (c.room === v.room && c.num === v.num) c.exp = v.exp; else c.err("token"); return; }
    const off = disabled();
    if (off) { event(v.room, v.num, "refused", "disabled"); c.err("disabled", off); return c.close(); }
    if (!rooms.has(v.room) && rooms.size >= MAX_ROOMS) { event(v.room, v.num, "refused", "too many rooms"); return c.err("full"); }
    leave(c);
    // the relay credentials first (Cloudflare's API, at most 4 s): the rider enters the room only with them - a peer that calls him
    // before his "welcome" would meet a connection without a relay
    c.joining = (c.joining || 0) + 1; const mine = c.joining;
    iceFor(v.num).then((ice) => { if (conns.has(c) && c.joining === mine) enter(c, v, ice); });
    return;
  }
  if (!c.room && m.type === "leave") { c.joining = (c.joining || 0) + 1; return; }   // (left while the relay credentials were fetched)
  if (!c.room) return c.err("proto");
  return onRoomMessage(c, m);
}
function enter(c, v, ice) {
  {
    let r = rooms.get(v.room); if (!r) { if (rooms.size >= MAX_ROOMS) return c.err("full"); r = new Map(); rooms.set(v.room, r); }
    const old = r.get(v.num);
    // the race number is held: only the same rider (same Steam ID in the token) may take it over - a rejoin after a crash. Anyone
    // else is refused instead of kicking the rider out and listening in (a token's number is not proof of whose it is)
    if (old && old !== c && old.guid && v.guid && old.guid !== v.guid) { event(v.room, v.num, "refused", "number in use"); return c.err("number in use"); }
    if (old && old !== c) { old.err("replaced"); leave(old); old.close(); }
    if (r.size >= MAX_ROOM) { event(v.room, v.num, "refused", "full"); return c.err("full"); }
    c.room = v.room; c.num = v.num; c.exp = v.exp; c.guid = v.guid || ""; c.since = Date.now(); c.stat = null;   // (Steam ID: shown in the admin view for abuse reports)
    event(v.room, v.num, "join", old && old !== c ? "replaced an older connection" : "");
    const peers = [...r.keys()];
    r.set(v.num, c);
    c.send({ type: "welcome", you: v.num, peers, ice });
    roomSend(v.room, v.num, { type: "peer-join", num: v.num });
  }
}
function onRoomMessage(c, m) {
  if (m.type === "signal") {
    const to = rooms.get(c.room) && rooms.get(c.room).get(m.to);
    if (to && to !== c && m.data && typeof m.data === "object") to.send({ type: "signal", from: c.num, data: m.data });
    return;
  }
  if (m.type === "leave") { leave(c); return; }
  if (m.type === "stat") {   // (admin view only - kept as plain, length-limited values)
    // name (abuse reports, with the race number and the token's Steam ID), settings and link quality - memory only
    const n = (v, lo, hi) => Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : 0;
    c.stat = { at: Date.now(), ver: String(m.ver || "").slice(0, 16), name: String(m.name || "").slice(0, 64), mic: !!m.mic, tx: !!m.tx,
               mode: Number.isInteger(m.mode) ? m.mode : -1, range: n(m.range, 0, 1000), filter: n(m.filter, 0, 9),
               links: Array.isArray(m.links) ? Math.min(m.links.length, 64) : n(m.links, 0, 64),
               rtt: n(m.rtt, 0, 100000), loss: n(m.loss, 0, 100), relay: n(m.relay, 0, 64), direct: m.direct === 1 };
    if (m.use && typeof m.use === "object") usageAdd(m.use);
    return;
  }
}

// ---------------------------------------------------------------- admin login (public side)
const sessions = new Map();   // token -> expiry (ms)
const fails = new Map();      // ip -> [times of failed logins]
let failsAll = [];
function checkPassword(pw) {
  const p = ADMIN_HASH.split("$");   // scrypt$N$r$p$salt$hash
  if (p.length !== 6 || p[0] !== "scrypt") return false;
  try {
    const want = Buffer.from(p[5], "base64");
    const got = crypto.scryptSync(String(pw), Buffer.from(p[4], "base64"), want.length, { N: +p[1], r: +p[2], p: +p[3], maxmem: 64 * 1024 * 1024 });
    return got.length === want.length && crypto.timingSafeEqual(got, want);
  } catch (e) { return false; }
}
function clientIp(req) { return String(req.headers["cf-connecting-ip"] || req.socket.remoteAddress || "?").slice(0, 64); }
function session(req) {
  const m = /(?:^|;\s*)pcadm=([A-Za-z0-9_-]{43})/.exec(req.headers.cookie || ""); if (!m) return false;
  const exp = sessions.get(m[1]); if (!exp || exp < Date.now()) { sessions.delete(m[1]); return false; }
  return true;
}
const SEC_HEADERS = { "Cache-Control": "no-store, private", "CDN-Cache-Control": "no-store", "Cloudflare-CDN-Cache-Control": "no-store",   // (the zone caches everything - see README "Admin view")
  "X-Frame-Options": "DENY", "X-Content-Type-Options": "nosniff", "Referrer-Policy": "no-referrer",
  "Content-Security-Policy": "default-src 'self'; script-src 'unsafe-inline' 'self'; style-src 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; form-action 'self'" };
function loginPage(msg) {
  return `<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>MXB TrackTalk - admin</title>
<style>body{font:15px Segoe UI,Arial,sans-serif;background:#16171a;color:#e6e6e6;display:grid;place-items:center;min-height:90vh}
form{background:#1e2024;border-radius:12px;padding:24px 26px;width:300px}h1{font-size:18px;margin:0 0 14px}input{width:100%;box-sizing:border-box;padding:9px;border-radius:7px;border:1px solid #3a3c42;background:#121315;color:#eee;font:inherit}
button{margin-top:12px;width:100%;padding:9px;border:0;border-radius:7px;background:#5ccf3c;color:#111;font:600 15px Segoe UI,Arial,sans-serif;cursor:pointer}p{color:#e6463c;margin:10px 0 0;font-size:13px}</style>
<form method=post action="login?n=${crypto.randomBytes(9).toString("base64url")}"><h1>MXB TrackTalk - voice rooms</h1><input type=password name=password autofocus autocomplete=current-password placeholder="Admin password"><button>Log in</button>${msg ? "<p>" + msg + "</p>" : ""}</form>`;
}
function adminPublic(req, res) {
  const url = req.url.split("?")[0];
  if (!ADMIN_HASH) { res.writeHead(200, { ...SEC_HEADERS, "Content-Type": "text/html; charset=utf-8" }); return res.end(loginPage("Admin login is not set up on the server yet.")); }
  if (url === "/login" && req.method === "POST") {
    const ip = clientIp(req), now = Date.now();
    const mine = (fails.get(ip) || []).filter((t) => now - t < 300000); failsAll = failsAll.filter((t) => now - t < 300000);
    if (mine.length >= 5 || failsAll.length >= 30) { res.writeHead(429, { ...SEC_HEADERS, "Content-Type": "text/html; charset=utf-8" }); return res.end(loginPage("Too many attempts - try again in a few minutes.")); }
    let body = ""; req.on("data", (d) => { body += d; if (body.length > 2048) req.destroy(); });
    req.on("end", () => {
      const pw = new URLSearchParams(body).get("password") || "";
      if (!checkPassword(pw)) {
        mine.push(now); fails.set(ip, mine); failsAll.push(now); event("", -1, "admin login failed", "");
        res.writeHead(403, { ...SEC_HEADERS, "Content-Type": "text/html; charset=utf-8" }); return res.end(loginPage("Wrong password."));
      }
      const tok = crypto.randomBytes(32).toString("base64url");
      if (sessions.size > 50) sessions.clear();
      sessions.set(tok, now + 12 * 3600 * 1000); fails.delete(ip); event("", -1, "admin login", "");
      res.writeHead(303, { ...SEC_HEADERS, Location: "./?s=" + crypto.randomBytes(12).toString("base64url"), "Set-Cookie": `pcadm=${tok}; HttpOnly; Secure; SameSite=Strict; Path=/; Max-Age=43200` });
      res.end();
    });
    return;
  }
  if (url === "/logout") {
    const m = /(?:^|;\s*)pcadm=([A-Za-z0-9_-]{43})/.exec(req.headers.cookie || ""); if (m) sessions.delete(m[1]);
    res.writeHead(303, { ...SEC_HEADERS, Location: "./?o=" + crypto.randomBytes(12).toString("base64url"), "Set-Cookie": "pcadm=; HttpOnly; Secure; SameSite=Strict; Path=/; Max-Age=0" }); return res.end();
  }
  if (!session(req)) { res.writeHead(url === "/state" ? 401 : 200, { ...SEC_HEADERS, "Content-Type": "text/html; charset=utf-8" }); return res.end(url === "/state" ? "" : loginPage("")); }
  if (url === "/state") { res.writeHead(200, { ...SEC_HEADERS, "Content-Type": "application/json" }); return res.end(JSON.stringify(adminState())); }
  if (url === "/") { res.writeHead(200, { ...SEC_HEADERS, "Content-Type": "text/html; charset=utf-8" }); return res.end(ADMIN_HTML.replace("<h1>", '<a href="logout" style="float:right;color:#9a9a9a">Log out</a><h1>')); }
  res.writeHead(404, SEC_HEADERS); res.end();
}

const server = http.createServer((req, res) => {
  // GET /counts: riders connected to voice per game server right now (TrackTalk riders in the server browser) -
  // aggregated numbers only, no names / GUIDs; servers.mxb-mods.com pulls it for /api/voice/counts
  if (req.method === "GET" && req.url.split("?")[0] === "/counts") {
    const servers = {}; for (const [room, r] of rooms) if (r.size > 0 && /^\d{1,3}(\.\d{1,3}){3}:\d{1,5}$/.test(room)) servers[room] = r.size;
    res.writeHead(200, { "Content-Type": "application/json", "Cache-Control": "no-store", "Access-Control-Allow-Origin": "*", "X-Content-Type-Options": "nosniff" });
    return res.end(JSON.stringify({ updated: Math.floor(Date.now() / 1000), servers }));
  }
  if (req.url !== "/healthz") return adminPublic(req, res);
  if (req.url === "/healthz") {
    let peers = 0; for (const r of rooms.values()) peers += r.size;
    res.writeHead(200, { "Content-Type": "application/json", "Cache-Control": "no-store" });
    return res.end(JSON.stringify({ ok: true, rooms: rooms.size, peers }));
  }
  res.writeHead(404); res.end();
});
server.on("upgrade", (req, sock) => {
  const key = req.headers["sec-websocket-key"];
  if (!req.url.startsWith("/ws") || !key || (req.headers.upgrade || "").toLowerCase() !== "websocket") { sock.destroy(); return; }
  const accept = crypto.createHash("sha1").update(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
  sock.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n");
  sock.setNoDelay(true);
  // the client's address: Cloudflare's header only when the connection comes from the local proxy / tunnel (loopback), else the socket's
  const ra = String(sock.remoteAddress || ""), ip = (ra === "127.0.0.1" || ra === "::1" || ra === "::ffff:127.0.0.1") ? String(req.headers["cf-connecting-ip"] || ra).slice(0, 64) : ra;
  if (conns.size >= MAX_CONNS || (perIp.get(ip) || 0) >= MAX_PER_IP) { sock.destroy(); return; }
  perIp.set(ip, (perIp.get(ip) || 0) + 1);
  const c = { born: Date.now(), id: nextId++, room: null, num: -1, exp: 0, alive: true, buf: Buffer.alloc(0), count: 0, second: 0,
    raw: (f) => { if (sock.destroyed) return; if (sock.writableLength > MAX_BUFFERED) { sock.destroy(); return; } sock.write(f); },   // (a reader that does not read is dropped)
    send: (o) => c.raw(frame(JSON.stringify(o))),
    err: (e, msg) => c.send(msg ? { type: "error", error: e, message: msg } : { type: "error", error: e }),
    close: () => { try { sock.end(ctrl(0x8)); } catch (e) {} setTimeout(() => sock.destroy(), 1000); } };
  sock.on("data", (d) => {
    c.buf = Buffer.concat([c.buf, d]);
    if (c.buf.length > MAX_MSG * 2) { c.err("proto"); c.close(); return; }
    for (;;) {
      if (c.buf.length < 2) return;
      const op = c.buf[0] & 0x0f, masked = (c.buf[1] & 0x80) !== 0; let len = c.buf[1] & 0x7f, o = 2;
      if (len === 126) { if (c.buf.length < 4) return; len = c.buf.readUInt16BE(2); o = 4; }
      else if (len === 127) { if (c.buf.length < 10) return; const big = c.buf.readBigUInt64BE(2); if (big > BigInt(MAX_MSG)) { c.close(); return; } len = Number(big); o = 10; }
      if (!masked || len > MAX_MSG) { c.close(); return; }   // (clients must mask)
      if (c.buf.length < o + 4 + len) return;
      const mask = c.buf.subarray(o, o + 4), data = Buffer.from(c.buf.subarray(o + 4, o + 4 + len));
      for (let i = 0; i < data.length; i++) data[i] ^= mask[i & 3];
      c.buf = c.buf.subarray(o + 4 + len);
      if (op === 0x8) { c.close(); return; }
      if (op === 0x9) { c.raw(ctrl(0xA, data)); continue; }
      if (op === 0xA) { c.alive = true; continue; }
      if (op !== 0x1) continue;   // (text only; no fragmented frames expected from browsers for these small messages)
      const s = Math.floor(Date.now() / 1000); if (s !== c.second) { c.second = s; c.count = 0; }
      if (++c.count > MAX_RATE) { c.err("rate"); continue; }
      onMessage(c, data.toString("utf8"));
    }
  });
  let counted = true;
  const done = () => { leave(c); conns.delete(c); if (counted) { counted = false; const n = (perIp.get(ip) || 1) - 1; if (n > 0) perIp.set(ip, n); else perIp.delete(ip); } };
  sock.on("close", done); sock.on("error", done);
  conns.add(c); c.sock = sock;
});
const conns = new Set(), perIp = new Map();
// ---------------------------------------------------------------- admin view (localhost only)
let names = {}, namesAt = 0;   // "ip:port" -> {name, track} from servers.mxb-mods.com (refreshed every 60 s while the view is used)
function fetchNames() {
  if (Date.now() - namesAt < 60000) return; namesAt = Date.now();
  require("https").get("https://servers.mxb-mods.com/api/servers", { headers: { "User-Agent": "MXB-TrackTalk-signal" }, timeout: 8000 }, (res) => {
    let b = ""; res.on("data", (d) => { if (b.length < 4e6) b += d; });
    res.on("end", () => { try { const n = {}; (JSON.parse(b).servers || []).forEach((s) => { n[s.addr] = { name: s.name || "", track: s.track_info && s.track_info.name || s.track || "" }; }); names = n; } catch (e) {} });
  }).on("error", () => {});
}
function adminState() {
  fetchNames();
  const out = [];
  for (const [room, r] of rooms) {
    const riders = [];
    for (const [num, c] of r) riders.push({ num, guid: c.guid || "", since: c.since || 0, stat: c.stat });
    riders.sort((a, b) => a.num - b.num);
    out.push({ room, server: names[room] || null, riders });
  }
  const d = new Date().toISOString().slice(0, 10), m = d.slice(0, 7), z = { cf: 0, own: 0, rs: 0, ds: 0 };
  return { now: Date.now(), rooms: out, events: events.slice(-120).reverse(),
           usage: { month: m, thisMonth: usage.months[m] || z, today: usage.days[d] || z, months: usage.months, freeGB: 1000 } };
}
const ADMIN_HTML = `<!doctype html><meta charset="utf-8"><title>MXB TrackTalk - voice rooms</title>
<style>body{font:14px Segoe UI,Arial,sans-serif;background:#16171a;color:#e6e6e6;margin:20px}h1{font-size:20px}h2{font-size:16px;margin:22px 0 6px}
table{border-collapse:collapse;width:100%;margin-bottom:8px}td,th{padding:5px 8px;border-bottom:1px solid #2c2e33;text-align:left;font-variant-numeric:tabular-nums}
th{color:#9a9a9a;font-weight:600}.ok{color:#7cd63c}.off{color:#e6463c}.dim{color:#8a8a8a}.box{background:#1e2024;border-radius:10px;padding:10px 14px;margin-bottom:12px}
small{color:#8a8a8a}.bar{height:8px;background:#2c2e33;border-radius:4px;overflow:hidden;margin:6px 0 4px}.bar i{display:block;height:100%;background:#5ccf3c}.bar i.warn{background:#e6a23c}.bar i.over{background:#e6463c}
</style><h1>MXB TrackTalk - voice rooms <small id=t></small></h1><h2>Relay usage</h2><div class=box id=u></div><div id=r></div><h2>Events</h2><div class=box><table id=e></table></div>
<script>
const esc=s=>String(s).replace(/[&<>"]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"})[c]);
const ago=t=>{const s=Math.round((Date.now()-t)/1000);return s<60?s+" s":s<3600?Math.round(s/60)+" min":Math.round(s/3600)+" h"};
const MODE=["push to talk","voice activation","always on","listen only"];
async function tick(){try{const j=await (await fetch("state?n="+crypto.randomUUID(),{cache:"no-store",credentials:"same-origin"})).json();
const U=j.usage;if(U){const gb=b=>(b/1e9).toFixed(b<1e9?3:1)+" GB",h=s=>(s/3600).toFixed(1)+" h",mo=U.thisMonth,pct=Math.min(100,100*mo.cf/(U.freeGB*1e9));
document.getElementById("u").innerHTML='<b>'+esc(U.month)+'</b> - Cloudflare TURN: <b>'+gb(mo.cf)+'</b> of '+U.freeGB+' GB free ('+pct.toFixed(1)+' %)'+
'<div class=bar><i class="'+(pct>=100?"over":pct>=80?"warn":"")+'" style="width:'+pct+'%"></i></div>'+
'our own TURN: '+gb(mo.own)+' - voice links: '+h(mo.rs)+' through a relay, '+h(mo.ds)+' direct'+
'<br><small>Today: Cloudflare '+gb(U.today.cf)+', own '+gb(U.today.own)+', links '+h(U.today.rs)+' relayed / '+h(U.today.ds)+' direct. Measured by the TrackTalk clients (1.0.28 and newer) - an estimate; the exact numbers are in the Cloudflare dashboard (Realtime > TURN). Link time = rider pairs, both sides counted.</small>';}
document.getElementById("t").textContent=j.rooms.length+" room(s), "+j.rooms.reduce((a,r)=>a+r.riders.length,0)+" rider(s) - "+new Date(j.now).toLocaleTimeString();
document.getElementById("r").innerHTML=j.rooms.map(r=>'<h2>'+esc(r.server?r.server.name:"(unknown server)")+' <small>'+esc(r.room)+(r.server&&r.server.track?" - "+esc(r.server.track):"")+'</small></h2><div class=box><table><tr><th>#</th><th>Rider</th><th>Steam ID</th><th>Plugin</th><th>Microphone</th><th>Sending</th><th>Range</th><th>Noise filter</th><th>Links</th><th>Round trip</th><th>Loss</th><th>Since</th><th>Status</th></tr>'+
r.riders.map(p=>{const s=p.stat;return '<tr><td>'+p.num+'</td><td>'+esc(s?s.name:"")+'</td><td class=dim>'+esc(p.guid)+'</td><td>'+esc(s?s.ver:"?")+'</td><td class='+(s&&s.mic?"ok":"off")+'>'+(s?(s.mic?"on":"off")+" <small>"+(MODE[s.mode]||"")+"</small>":"?")+'</td><td class='+(s&&s.tx?"ok":"dim")+'>'+(s?(s.tx?"&#9679; sending":"-"):"")+'</td><td>'+(s?s.range+" m":"")+'</td><td>'+(s?(["off","normal","strong"][s.filter]||""):"")+'</td><td>'+(s?s.links+"/"+(r.riders.length-1)+(s.relay?" <small>("+s.relay+" relayed)</small>":"")+(s.direct?" <small>direct allowed</small>":""):"")+'</td><td>'+(s&&s.rtt?s.rtt+" ms":"")+'</td><td class='+(s&&s.loss>=5?"off":"")+'>'+(s&&s.links?s.loss+" %":"")+'</td><td>'+ago(p.since)+'</td><td class=dim>'+(s?"status "+ago(s.at)+" ago":"no status yet")+'</td></tr>'}).join("")+'</table></div>').join("")||'<div class="box dim">Nobody in voice right now.</div>';
document.getElementById("e").innerHTML='<tr><th>Time</th><th>Server</th><th>#</th><th>Event</th><th></th></tr>'+j.events.map(e=>'<tr><td>'+new Date(e.t).toLocaleTimeString()+'</td><td class=dim>'+esc(e.room)+'</td><td>'+(e.num>0?e.num:"")+'</td><td class='+(e.ev==="join"?"ok":e.ev==="refused"?"off":"")+'>'+e.ev+'</td><td class=dim>'+esc(e.info)+'</td></tr>').join("");
}catch(e){document.getElementById("t").textContent="(no answer)"}}
tick();setInterval(tick,2000);
</script>`;
http.createServer((req, res) => {
  if (req.url === "/state") { res.writeHead(200, { "Content-Type": "application/json", "Cache-Control": "no-store" }); return res.end(JSON.stringify(adminState())); }
  if (req.url === "/" || req.url === "/index.html") { res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-store" }); return res.end(ADMIN_HTML); }
  res.writeHead(404); res.end();
}).listen(ADMIN_PORT, "127.0.0.1", () => log(`admin view on 127.0.0.1:${ADMIN_PORT}`));
setInterval(() => {   // every 5 s: the off switch, and connections that never sent a room token
  const off = disabled();
  for (const c of conns) {
    if (off && c.room) { c.err("disabled", off); leave(c); c.close(); continue; }
    if (!c.room && !c.joining && Date.now() - c.born > JOIN_TIMEOUT_MS) c.sock.destroy();
  }
}, 5000);
setInterval(() => {   // keepalive, and tokens that ran out (a client sends "refresh" every minute)
  const now = Math.floor(Date.now() / 1000);
  for (const c of conns) {
    if (!c.alive || (c.room && c.exp + 60 < now)) { c.err(c.alive ? "expired" : "timeout"); leave(c); c.sock.destroy(); continue; }
    c.alive = false; c.raw(ctrl(0x9));
  }
}, 30000);
server.listen(PORT, HOST, () => log(`voice signalling on ${HOST}:${PORT}`));
setInterval(() => { let p = 0; for (const r of rooms.values()) p += r.size; if (p) log(`rooms ${rooms.size}, peers ${p}`); }, 300000);
