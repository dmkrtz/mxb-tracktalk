// Live test of the relay against the real voice service (wss://voice.mxb-mods.com/ws, or VOICE_TEST_WS): two headless Edge pages
// with voice.js and a fake microphone join the test room with two short-lived room tokens the operator made for it, then
//   1. both relay only (the default): connected, the link goes through a relay, no own address in any offer / answer, sound arrives
//   2. A allows direct connections, B relay only: they still talk, B offers no own address
// The tokens come from the file named in VOICE_TEST_TOKENS (two lines: rider A, rider B) and are never printed.
// node test-webrtc-live.mjs
import { spawn } from "node:child_process";
import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
const here = path.dirname(fileURLToPath(import.meta.url)), web = path.join(here, "..", "web");
const WS = process.env.VOICE_TEST_WS || "wss://voice.mxb-mods.com/ws", WEB = 19891, DBG = 19892;
const [TA, TB] = fs.readFileSync(process.env.VOICE_TEST_TOKENS, "utf8").split(/\r?\n/).map((s) => s.trim()).filter(Boolean);
const numOf = (t) => JSON.parse(Buffer.from(t.split(".")[0].replace(/-/g, "+").replace(/_/g, "/"), "base64").toString()).num;
const NA = numOf(TA), NB = numOf(TB);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };

const test = `<!doctype html><meta charset=utf-8><script>window.__out=[];window.PV_TEST={postMessage:function(m){window.__out.push(m)}};</script><script src="voice.js"></script>`;
const web_ = http.createServer((q, s) => {
  const u = q.url.split("?")[0];
  if (u === "/test.html") { s.writeHead(200, { "Content-Type": "text/html" }); return s.end(test); }
  const f = path.join(web, path.basename(u)); if (!fs.existsSync(f)) { s.writeHead(404); return s.end(); }
  s.writeHead(200, { "Content-Type": "text/javascript" }); s.end(fs.readFileSync(f));
}).listen(WEB, "127.0.0.1");
const edge = ["C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe", "C:/Program Files/Microsoft/Edge/Application/msedge.exe"].find((p) => fs.existsSync(p));
const tmp = fs.mkdtempSync(path.join(process.env.TEMP, "pvlive-"));
const br = spawn(edge, ["--headless=new", "--remote-debugging-port=" + DBG, "--user-data-dir=" + tmp, "--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream",
  "--autoplay-policy=no-user-gesture-required", "--no-first-run", "about:blank"], { stdio: "ignore" });
await sleep(2500);
async function page() {
  const t = await (await fetch(`http://127.0.0.1:${DBG}/json/new?http://127.0.0.1:${WEB}/test.html`, { method: "PUT" })).json();
  const ws = new WebSocket(t.webSocketDebuggerUrl); let id = 0; const pend = {};
  await new Promise((r) => (ws.onopen = r));
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend[m.id]) { pend[m.id](m); delete pend[m.id]; } };
  const send = (method, params = {}) => new Promise((r) => { const i = ++id; pend[i] = r; ws.send(JSON.stringify({ id: i, method, params })); });
  await send("Runtime.enable");
  return { ev: async (e) => (await send("Runtime.evaluate", { expression: e, awaitPromise: true, returnByValue: true })).result.result.value, close: () => ws.close() };
}
const A = await page(), B = await page();
await sleep(1500);
let dirA = 0, dirB = 0;
const pos = JSON.stringify([[NA, 0, 0, 0, 0], [NB, 20, 0, 0, 0]]);
const tick = (tok, dir) => `PV.onTick({type:"tick",cfg:{enabled:1,volume:100,mic:100,range:60,mode:2,muteAll:0,vad:50,direct:${dir},server:${JSON.stringify(WS)}},ptt:false,inEvent:true,room:{token:${JSON.stringify(tok)},exp:0},pos:${pos}});1`;
const loop = setInterval(() => { A.ev(tick(TA, dirA)); B.ev(tick(TB, dirB)); }, 100);
// per page: link state, the selected pair's candidate types, whether an own (host / srflx) address was in the local description
const probe = `(async()=>{const p=Object.values(PV.peers)[0];if(!p)return JSON.stringify({c:"none"});const r=await p.pc.getStats();let pair=null,c={};
  r.forEach(s=>{if(s.type==="candidate-pair"&&s.nominated&&s.state==="succeeded")pair=s;if(s.type==="local-candidate"||s.type==="remote-candidate")c[s.id]=s;});
  const sdp=(p.pc.localDescription||{}).sdp||"";return JSON.stringify({c:p.pc.connectionState,local:pair&&c[pair.localCandidateId]?c[pair.localCandidateId].candidateType:"",
  remote:pair&&c[pair.remoteCandidateId]?c[pair.remoteCandidateId].candidateType:"",own:/typ (host|srflx|prflx)/.test(sdp),relayCand:/typ relay/.test(sdp),
  st:__out.filter(m=>m.type==="status").slice(-1)[0]});})()`;
const level = `new Promise(r=>{const p=Object.values(PV.peers)[0];if(!p||!p.src){r(-1);return;}const a=p.src.context.createAnalyser();p.gain.connect(a);const b=new Float32Array(a.fftSize);let mx=0,n=0;const t=setInterval(()=>{a.getFloatTimeDomainData(b);let s=0;for(const x of b)s+=x*x;mx=Math.max(mx,Math.sqrt(s/b.length));if(++n>=30){clearInterval(t);r(mx);}},50);})`;
async function waitConnected(label) {
  let a = null, b = null;
  for (let i = 0; i < 50; i++) {
    await sleep(500);
    a = JSON.parse(await A.ev(probe)); b = JSON.parse(await B.ev(probe));
    if (a.c === "connected" && b.c === "connected" && a.local && b.local) break;
  }
  console.log(label, "A:", JSON.stringify({ c: a.c, local: a.local, remote: a.remote, own: a.own, relayCand: a.relayCand }), "B:", JSON.stringify({ c: b.c, local: b.local, remote: b.remote, own: b.own, relayCand: b.relayCand }));
  return { a, b };
}
try {
  // 1. both relay only
  let r = await waitConnected("relay-relay");
  ok(r.a.c === "connected" && r.b.c === "connected", "relay only on both sides: connected through the live service");
  ok(r.a.local === "relay" && r.b.local === "relay", "both links use a relay (TURN)");
  ok(!r.a.own && !r.b.own && r.a.relayCand && r.b.relayCand, "no own address offered, only relay addresses");
  await sleep(2500);
  const lv1 = await A.ev(level);
  ok(lv1 > 0.001, "A hears B through the relay (level " + Number(lv1).toFixed(4) + ")");
  await sleep(11000);   // (the relay count in the status comes from the 10 s statistics)
  const sA = JSON.parse(await A.ev(probe)).st;
  ok(sA && sA.peers === 1 && sA.relay === 1, "status to the plugin: 1 connection, 1 through the relay (" + JSON.stringify(sA) + ")");
  // 2. A allows direct connections, B stays relay only
  dirA = 1;
  r = await waitConnected("direct-relay");
  ok(r.a.c === "connected" && r.b.c === "connected", "direct + relay only: they still talk");
  ok(!r.b.own, "the relay-only rider still offers no own address");
  ok(r.b.local === "relay", "the relay-only rider's side of the link is a relay");
  await sleep(2500);
  const lv2 = await B.ev(level);
  ok(lv2 > 0.001, "B hears A (level " + Number(lv2).toFixed(4) + ")");
} catch (err) { console.log("FAIL exception " + err); fails++; }
const logs = (await A.ev(`JSON.stringify(__out.filter(m=>m.type==="log").map(m=>m.text).filter(t=>/ice:|relay|connections:|failed/.test(t)))`));
console.log("page log A:", logs);
clearInterval(loop); await A.ev("1"); A.close(); B.close(); br.kill(); web_.close();
console.log(fails ? fails + " FAILED" : "all passed"); process.exit(fails ? 1 : 0);
