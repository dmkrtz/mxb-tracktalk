// Test of the noise guard's decision (web/voice.js guardStep): speech with pauses never trips it, a level that stays loud for 20 s
// does, a short dip resets it, quiet resets it.   node test-guard.js
"use strict";
const fs = require("fs"), path = require("path");
global.window = { PV_TEST: { postMessage() {} } };
eval(fs.readFileSync(path.join(__dirname, "..", "web", "voice.js"), "utf8"));
const step = window.PV.guardStep;
let fails = 0; const ok = (c, t) => { console.log((c ? "PASS " : "FAIL ") + t); if (!c) fails++; };
// a run of 100 ms steps: level(t) -> dB; returns the time it tripped (ms) or -1
function run(level, ms) { const g = { since: 0, dip: 0 }; for (let t = 0; t <= ms; t += 100) if (step(g, level(t), t + 1)) return t; return -1; }
ok(run(() => -25, 30000) >= 19900 && run(() => -25, 30000) <= 20100, "constant loud noise trips after 20 s");
ok(run((t) => (t % 3000 < 2500 ? -24 : -60), 120000) === -1, "speech: 2.5 s talking, 0.5 s pause - never trips (2 min)");
ok(run((t) => (t % 10000 < 9600 ? -24 : -60), 120000) === -1, "long sentences with a short breath (0.4 s) - never trips");
ok(run((t) => (t % 10000 < 9900 ? -24 : -60), 60000) >= 19900, "a dip shorter than 0.3 s does not count as a pause");
ok(run(() => -45, 60000) === -1, "a steady quiet hum (below the loud level) never trips");
ok(run((t) => (t < 15000 ? -25 : t < 16000 ? -60 : -25), 40000) >= 35900, "a 1 s pause starts the count again");
console.log(fails ? fails + " FAILED" : "all passed"); process.exit(fails ? 1 : 0);
