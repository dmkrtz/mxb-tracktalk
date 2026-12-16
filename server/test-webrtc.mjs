// End-to-end test of voice.js without the game: signal.js (throw-away secret) + two headless Edge pages with a fake
// microphone (a tone). Rider #280 at (0,0,0), rider #19 at 20 m east (in range) -> both connect, hear each other;
// then #19 goes to 200 m (out of range 60 m) -> his gain goes to 0. These riders allow direct connections (no relay on loopback);
// at the end both switch to relay only: without a relay (TURN) server no link may start and no own address may be offered.
// node test-webrtc.mjs
import { spawn } from "node:child_process";
import crypto from "node:crypto";
import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
const here = path.dirname(fileURLToPath(import.meta.url)), web = path.join(here, "..", "web");
const SECRET = crypto.randomBytes(32).toString("hex"), SIG = 19790, WEB = 19791, ROOM = "1.2.3.4:54210";
const b64u = (b) => Buffer.from(b).toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
const token = (num) => { const j = { room: ROOM, guid: "FF01100001000000" + String(num).padStart(2, "0").slice(-2), num, exp: Math.floor(Date.now() / 1000) + 600 };
  return b64u(JSON.stringify(j)) + "." + b64u(crypto.createHmac("sha256", SECRET).update(`${j.room}|${j.guid}|${j.num}|${j.exp}`).digest()); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };

const sig = spawn(process.execPath, [path.join(here, "signal.js"), "--port", String(SIG), "--admin-port", String(SIG + 3)]   /* (the admin view: not 8792 - a running voice service has it) */, { env: { ...process.env, VOICE_TOKEN_SECRET: SECRET }, stdio: "ignore" });
const test = `<!doctype html><meta charset=utf-8><script>window.__out=[];window.PV_TEST={postMessage:function(m){window.__out.push(m)}};</script><script src="voice.js"></script>`;
const web_ = http.createServer((q, s) => {
  const u = q.url.split("?")[0];
  if (u === "/test.html") { s.writeHead(200, { "Content-Type": "text/html" }); return s.end(test); }
  const f = path.join(web, path.basename(u)); if (!fs.existsSync(f)) { s.writeHead(404); return s.end(); }
  s.writeHead(200, { "Content-Type": "text/javascript" }); s.end(fs.readFileSync(f));
}).listen(WEB, "127.0.0.1");

const edge = ["C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe", "C:/Program Files/Microsoft/Edge/Application/msedge.exe"].find((p) => fs.existsSync(p));
const tmp = fs.mkdtempSync(path.join(process.env.TEMP, "pvtest-"));
const br = spawn(edge, ["--headless=new", "--remote-debugging-port=19792", "--user-data-dir=" + tmp, "--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream",
  "--autoplay-policy=no-user-gesture-required", "--no-first-run", "about:blank"], { stdio: "ignore" });
await sleep(2500);

async function page() {
  const t = await (await fetch("http://127.0.0.1:19792/json/new?http://127.0.0.1:" + WEB + "/test.html", { method: "PUT" })).json();
  const ws = new WebSocket(t.webSocketDebuggerUrl); let id = 0; const pend = {};
  await new Promise((r) => (ws.onopen = r));
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend[m.id]) { pend[m.id](m); delete pend[m.id]; } };
  const send = (method, params = {}) => new Promise((r) => { const i = ++id; pend[i] = r; ws.send(JSON.stringify({ id: i, method, params })); });
  await send("Runtime.enable");
  return { ev: async (e) => (await send("Runtime.evaluate", { expression: e, awaitPromise: true, returnByValue: true })).result.result.value, close: () => ws.close() };
}
const A = await page(), B = await page();
await sleep(1500);
let direct = 1;   // (the setting "Direct connections" - relay only at the end)
const cfg = () => `{enabled:1,volume:100,mic:100,range:60,mode:2,muteAll:0,vad:50,direct:${direct},server:"ws://127.0.0.1:${SIG}/ws"}`;
let bExtra = "";   // (settings of #19 only: muted, his range)
const tick = (num, pos, extra = "") => `PV.onTick({type:"tick",cfg:Object.assign(${cfg()},{${extra}}),ptt:false,inEvent:true,room:{token:"${token(num)}",exp:0},pos:${JSON.stringify(pos)}});1`;
let bx = 20;
const loop = setInterval(() => { A.ev(tick(280, [[280, 0, 0, 0, 0], [19, bx, 0, 0, 0]])); B.ev(tick(19, [[280, 0, 0, 0, 0], [19, bx, 0, 0, 0]], bExtra)); }, 100);
let st = null;
for (let i = 0; i < 40; i++) {
  await sleep(500);
  st = { a: await A.ev(`JSON.stringify({s:__out.filter(m=>m.type==="status").slice(-1)[0],c:Object.values(PV.peers).map(p=>p.pc.connectionState)})`),
         b: await B.ev(`JSON.stringify({s:__out.filter(m=>m.type==="status").slice(-1)[0],c:Object.values(PV.peers).map(p=>p.pc.connectionState)})`) };
  if (st.a.includes('"connected"') && st.b.includes('"connected"')) break;
}
ok(st && st.a.includes('"connected"') && st.b.includes('"connected"'), "both riders connected by WebRTC: " + JSON.stringify(st));
await sleep(2500);
// the loudest 50 ms window within 1.5 s (the fake microphone only beeps once a second - one window could fall into the pause)
const level = `new Promise(r=>{const p=Object.values(PV.peers)[0];if(!p||!p.src){r(-1);return;}const a=p.src.context.createAnalyser();p.gain.connect(a);const b=new Float32Array(a.fftSize);let mx=0,n=0;const t=setInterval(()=>{a.getFloatTimeDomainData(b);let s=0;for(const x of b)s+=x*x;mx=Math.max(mx,Math.sqrt(s/b.length));if(++n>=30){clearInterval(t);r(mx);}},50);})`;
const lvIn = await A.ev(level);
ok(lvIn > 0.001, "#280 hears #19 at 20 m (level " + Number(lvIn).toFixed(4) + ")");
bx = 200; await sleep(1500);
const lvOut = await A.ev(level);
ok(lvOut < lvIn / 10, "#19 at 200 m (range 60 m) is not heard (level " + Number(lvOut).toFixed(5) + ")");
// the range is the speaker's: #19 at 20 m with HIS range 10 m is not heard; with his microphone muted (Ctrl+M) neither
bx = 20; bExtra = "range:10"; await sleep(2500);
const lvShort = await A.ev(level);
console.log("A sees #19:", await A.ev(`JSON.stringify(Object.values(PV.peers).map(p=>({range:p.range,g:p.g,dist:p.dist})))`), "B stSent:", await B.ev(`JSON.stringify(Object.values(PV.peers).map(p=>p.stSent))`));
ok(lvShort < lvIn / 10, "#19 at 20 m with his range 10 m is not heard (level " + Number(lvShort).toFixed(5) + ")");
bExtra = "range:60"; await sleep(2500);
const lvBack = await A.ev(level);
ok(lvBack > 0.001, "#19 with his range 60 m is heard again (level " + Number(lvBack).toFixed(4) + ")");
bExtra = "range:60,muted:1"; await sleep(1500);
const lvMuted = await A.ev(level);
ok(lvMuted < lvIn / 10, "#19 muted is not heard (level " + Number(lvMuted).toFixed(5) + ")");
ok(await A.ev(`Object.values(PV.peers)[0].micOff===true`), "#280 sees #19's microphone as off while he is muted");
// "Hear yourself" (settings page open, loop on): #19 hears his own microphone - and not any more when the page closes
bExtra = "range:60"; await sleep(500);
clearInterval(loop);
const loop2 = setInterval(() => { A.ev(tick(280, [[280, 0, 0, 0, 0], [19, 20, 0, 0, 0]])); B.ev(tick(19, [[280, 0, 0, 0, 0], [19, 20, 0, 0, 0]], "range:60").replace("ptt:false", "ptt:false,preview:true,loop:true")); }, 100);
await sleep(1500);
const lgOn = await B.ev(`PV.loopGain()`);
ok(lgOn > 0.5, "hear yourself: on (gain " + lgOn + ")");
const ownLevel = `new Promise(r=>{const n=PV.loopNode();if(!n){r(-1);return;}const a=n.context.createAnalyser();n.connect(a);const b=new Float32Array(a.fftSize);let mx=0,k=0;const t=setInterval(()=>{a.getFloatTimeDomainData(b);let s=0;for(const x of b)s+=x*x;mx=Math.max(mx,Math.sqrt(s/b.length));if(++k>=30){clearInterval(t);r(mx);}},50);})`;
const lvOwn = await B.ev(ownLevel);
ok(lvOwn > 0.001, "hear yourself: #19 hears what he sends (level " + Number(lvOwn).toFixed(4) + ")");
await sleep(1000);
const lvTest = await A.ev(level);
ok(lvTest < lvIn / 10, "hear yourself: meanwhile nobody else hears #19 (level at #280 " + Number(lvTest).toFixed(5) + ")");
clearInterval(loop2);
const loop3 = setInterval(() => { A.ev(tick(280, [[280, 0, 0, 0, 0], [19, 20, 0, 0, 0]])); B.ev(tick(19, [[280, 0, 0, 0, 0], [19, 20, 0, 0, 0]], "range:60,muted:1").replace("ptt:false", "ptt:false,preview:true,loop:true")); }, 100);
await sleep(1500);
const lvOwnMuted = await B.ev(ownLevel);
ok(lvOwnMuted < lvOwn / 10, "hear yourself while muted: silence, like in the game (level " + Number(lvOwnMuted).toFixed(5) + ")");
clearInterval(loop3);
// relay only (the default since TrackTalk 1.0.28): the links are built again with the relay policy - there is no relay here, so
// nothing may connect and no candidate (an own address) may be in any offer or answer
direct = 0;
const loop4 = setInterval(() => { A.ev(tick(280, [[280, 0, 0, 0, 0], [19, 20, 0, 0, 0]])); B.ev(tick(19, [[280, 0, 0, 0, 0], [19, 20, 0, 0, 0]], "range:60")); }, 100);
await sleep(6000);
clearInterval(loop4);
const relay = { a: await A.ev(`JSON.stringify({c:Object.values(PV.peers).map(p=>p.pc.connectionState),cand:Object.values(PV.peers).some(p=>/a=candidate/.test((p.pc.localDescription||{}).sdp||"")),log:__out.filter(m=>m.type==="log").map(m=>m.text).filter(t=>/relay|connections:/.test(t))})`),
                b: await B.ev(`JSON.stringify({c:Object.values(PV.peers).map(p=>p.pc.connectionState),cand:Object.values(PV.peers).some(p=>/a=candidate/.test((p.pc.localDescription||{}).sdp||"")),log:__out.filter(m=>m.type==="log").map(m=>m.text).filter(t=>/relay|connections:/.test(t))})`) };
ok(!relay.a.includes('"connected"') && !relay.b.includes('"connected"') && relay.a.includes("connections: relay only") && relay.b.includes("connections: relay only"),
   "relay only without a relay server: no link (" + JSON.stringify(relay) + ")");
ok(relay.a.includes('"cand":false') && relay.b.includes('"cand":false'), "relay only: no own address offered");
ok(relay.a.includes("sent no relay (TURN) server"), "relay only: the missing relay is logged");
const logs = await A.ev(`JSON.stringify(__out.filter(m=>m.type==="log").map(m=>m.text))`);
console.log("page log A:", logs);
console.log("page log B:", await B.ev(`JSON.stringify(__out.filter(m=>m.type==="log").map(m=>m.text).filter(t=>!/^state:/.test(t)))`));
clearInterval(loop); A.close(); B.close(); br.kill(); sig.kill(); web_.close();
console.log(fails ? fails + " FAILED" : "all passed"); process.exit(fails ? 1 : 0);
