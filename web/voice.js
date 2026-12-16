/* MXB TrackTalk (proximity voice) - runs in the plugin's hidden WebView2 (mxb_tracktalk.dlo).
 * In:  {"type":"tick", cfg:{enabled,volume,mic,range,mode,muteAll,vad,server,direct,idle (not riding: muted + nothing heard)}, ptt, inEvent, room:{token,exp}|null,
 *       pos:[[num,x,y,z,yaw],...]} ten times a second from the plugin.
 * Out: {"type":"status","text":...,"peers":n,"relay":m}, {"type":"log","text":...}.
 * Connections: through the voice service's relay (TURN) only - nobody sees your IP address - unless cfg.direct (the setting "Direct
 * connections"): then also directly, which shows your IP address to the riders you talk to. Both kinds talk to each other: a rider
 * with direct connections also has the relay, and a relay-only rider's relay reaches him.
 * Signalling (WebSocket, cfg.server): -> {"type":"join","token"} / {"type":"signal","to":num,"data"} / {"type":"leave"}
 *                                     <- {"type":"welcome","you":num,"peers":[num]} / {"type":"peer-join","num"} /
 *                                        {"type":"peer-leave","num"} / {"type":"signal","from":num,"data"} / {"type":"error","error"}
 * WebRTC mesh: the one who joins later calls the ones already there. Each peer: <audio> (muted, keeps the stream flowing) ->
 * Web Audio source -> panner (HRTF, distance) -> gain -> out. Positions: game x (east), y (up), z (north) -> audio x, y, -z.
 */
(function () {
  "use strict";
  var bridge = window.PV_TEST || (window.chrome && window.chrome.webview);
  function post(m) { try { bridge && bridge.postMessage(m); } catch (e) {} }
  function log(t) { post({ type: "log", text: String(t).slice(0, 900) }); }
  var lastStatus = "";
  var qNow = { rtt: 0, loss: 0 };
  function status(t) { var n = Object.keys(peers).filter(function (k) { return peers[k].connected; }).length, r = Math.min(quality.relay, n);
    var k = t + n + "/" + r + "/" + qNow.rtt + "/" + qNow.loss;
    if (k !== lastStatus) { lastStatus = k; post({ type: "status", text: t, peers: n, relay: r, rtt: qNow.rtt, loss: Math.round(qNow.loss) }); } }

  var ICE = [{ urls: "stun:stun.cloudflare.com:3478" }];   // (default - the voice service sends its list in "welcome": STUN and TURN)
  var direct = false;   // cfg.direct: direct connections allowed (else relay only - the policy of every new link)
  function hasTurn() { return ICE.some(function (x) { return [].concat(x.urls || []).some(function (u) { return /^turns?:/i.test(String(u)); }); }); }
  var micLogged = "";
  var ctx = null, micStream = null, micSrc = null, micGain = null, micAnalyser = null, micDelay = null, micOut = null, micTrack = null, micError = "";
  var ws = null, wsUrl = "", wsToken = "", room = "", me = -1, peers = {}, joined = false, retryAt = 0, lastTick = null;

  function audio() {
    if (!ctx) { ctx = new (window.AudioContext || window.webkitAudioContext)(); }
    if (ctx.state === "suspended") ctx.resume();
    return ctx;
  }
  // microphones (choose the device - saved by its name): the list goes to the plugin once labels are known
  var micWant = "", micUsing = null, devAt = 0;
  function listDevices() {
    if (!navigator.mediaDevices || !navigator.mediaDevices.enumerateDevices) return Promise.resolve([]);
    return navigator.mediaDevices.enumerateDevices().then(function (ds) {
      var mics = ds.filter(function (d) { return d.kind === "audioinput" && d.deviceId !== "default" && d.deviceId !== "communications" && d.label; });
      post({ type: "devices", list: mics.map(function (d) { return d.label; }) });
      return mics;
    }).catch(function () { return []; });
  }
  if (navigator.mediaDevices && navigator.mediaDevices.addEventListener) navigator.mediaDevices.addEventListener("devicechange", function () {
    listDevices().then(function () { if (micStream && micWant) restartMic(); });   // (the chosen one came back / went away)
  });
  // the microphone's filters (settings "Talking"): filter 0 off / 1 normal (the browser's noise suppression) / 2 strong (+ the voice band
  // only), echo cancellation, automatic gain
  var fx = { filter: 1, echo: true, agc: true }, micFx = "1|1|1", micFxUsed = "", micHp = null, micLp = null, micLoop = null, micLoopSrc = null, loopOn = false;
  function bandFor(f) { if (!micHp) return; var now = ctx.currentTime; micHp.frequency.setTargetAtTime(f >= 2 ? 150 : 20, now, 0.05); micLp.frequency.setTargetAtTime(f >= 2 ? 7000 : 20000, now, 0.05); }
  function takeFx(cfg) {
    var f = cfg.filter == null ? 1 : +cfg.filter, e = cfg.echo == null ? true : !!cfg.echo, g = cfg.agc == null ? true : !!cfg.agc;
    fx = { filter: f, echo: e, agc: g }; bandFor(f);
    micFx = (f > 0 ? 1 : 0) + "|" + (e ? 1 : 0) + "|" + (g ? 1 : 0);   // (what the browser does: noise suppression, echo cancellation, gain)
    if (micStream && micFxUsed && micFxUsed !== micFx) { log("microphone filters: noise " + f + ", echo " + (e ? 1 : 0) + ", gain " + (g ? 1 : 0)); restartMic(); }
  }
  // "Hear yourself" (test on the settings page): you hear exactly what would go out - filters, level, voice activation / push to talk
  function loopUpdate(cfg) {
    if (!micLoop) return;
    // the track is switched like in the game (also in the menus, where the plugin's tick does not switch it) - and nobody else gets it
    // meanwhile (place(): no sending to the riders while the test runs)
    if (loopOn && micTrack) micTrack.enabled = !cfg.muted && (cfg.mode === 2 || (cfg.mode === 0 && !!(lastTick && lastTick.ptt)) || (cfg.mode === 1 && (vadNode || vadTimer ? vad.open : false)));
    micLoop.gain.setTargetAtTime(loopOn ? 1 : 0, ctx.currentTime, 0.02);
  }
  function restartMic() {   // a new device: a new stream, the senders get the new track (no new negotiation)
    if (!micStream) return;
    try { micStream.getTracks().forEach(function (t) { t.stop(); }); micSrc.disconnect(); micGain.disconnect(); micHp.disconnect(); micLp.disconnect(); micDelay.disconnect(); micLoop.disconnect(); micLoopSrc.disconnect(); } catch (e) {}
    vadStop();
    micStream = micSrc = micGain = micAnalyser = micOut = micTrack = micDelay = micHp = micLp = micLoop = micLoopSrc = null; micError = "";
    Object.keys(peers).forEach(function (k) { if (peers[k].micAdded) peers[k].micAdded = "swap"; });
    startMic();
  }
  function startMic() {
    if (micStream || micError === "pending") return;
    micError = "pending";
    var want = micWant;
    (want ? listDevices() : Promise.resolve([])).then(function (mics) {
      var d = mics.filter(function (m) { return m.label === want; })[0];   // (by name; missing -> the Windows default)
      micUsing = d ? d.label : "";
      micFxUsed = micFx;   // (the browser's filters are fixed for a stream: another setting = a new stream, restartMic)
      return navigator.mediaDevices.getUserMedia({ audio: { deviceId: d ? { exact: d.deviceId } : undefined, echoCancellation: fx.echo, noiseSuppression: fx.filter > 0,
        autoGainControl: fx.agc }, video: false });
    }).then(function (s) {
      var a = audio(); micStream = s; micError = "";
      micSrc = a.createMediaStreamSource(s); micGain = a.createGain(); micAnalyser = a.createAnalyser(); micAnalyser.fftSize = 512;
      micOut = a.createMediaStreamDestination();
      micDelay = a.createDelay(0.2); micDelay.delayTime.value = vadMode ? VAD_PREROLL : 0;
      // "Strong" noise filter: also the voice band only (no rumble / wind below 150 Hz, no hiss above 7 kHz) - off / normal: open
      micHp = a.createBiquadFilter(); micHp.type = "highpass"; micLp = a.createBiquadFilter(); micLp.type = "lowpass"; bandFor(fx.filter);
      micLoop = a.createGain(); micLoop.gain.value = 0;   // "Hear yourself": what goes out, to your own ears (the settings page)
      micSrc.connect(micGain); micGain.connect(micHp); micHp.connect(micLp); micLp.connect(micAnalyser); micLp.connect(micDelay); micDelay.connect(micOut);
      micLoop.connect(a.destination);
      vadStart(a);
      micTrack = micOut.stream.getAudioTracks()[0]; micTrack.enabled = false;
      // "Hear yourself" plays the SENT track itself: exactly what the others get (closed voice activation = silence)
      micLoopSrc = a.createMediaStreamSource(new MediaStream([micTrack])); micLoopSrc.connect(micLoop);
      Object.keys(peers).forEach(function (k) { var p = peers[k]; if (p.tx && p.micAdded === "swap") { p.micAdded = true; p.sendOn = true; p.tx.sender.replaceTrack(micTrack).catch(function () {}); } else addMic(p); });
      log("microphone on" + (micUsing ? " (" + micUsing + ")" : want ? " (Windows default - '" + want + "' not found)" : ""));
      if (Date.now() - devAt > 2000) { devAt = Date.now(); listDevices(); }
    }).catch(function (e) { var m = "no microphone (" + (e && e.name || e) + ")"; if (m !== micLogged) log(m); micLogged = m; micError = m; });   // (logged once, not on every retry)
  }
  function addMic(p) {   // (one audio transceiver per peer; the microphone is put in without a new negotiation)
    if (!micTrack || !p.tx || p.micAdded) return;
    p.micAdded = true; p.sendOn = true;
    p.tx.sender.replaceTrack(micTrack).catch(function () { p.micAdded = false; });
  }
  function stopMic() {   // (settings preview over, not on a server: the microphone is free again)
    if (!micStream || Object.keys(peers).length) return;
    try { micStream.getTracks().forEach(function (t) { t.stop(); }); micSrc.disconnect(); micGain.disconnect(); micHp.disconnect(); micLp.disconnect(); micDelay.disconnect(); micLoop.disconnect(); micLoopSrc.disconnect(); } catch (e) {}
    vadStop();
    micStream = micSrc = micGain = micAnalyser = micOut = micTrack = micDelay = micHp = micLp = micLoop = micLoopSrc = null; micError = "";
    log("microphone off");
  }
  // the level on the same scale as the voice activation setting (0..100: threshold dB = -70 + level / 2)
  function micLevel() {
    if (!micAnalyser) return -1;
    if (!vadBuf) vadBuf = new Float32Array(micAnalyser.fftSize);
    micAnalyser.getFloatTimeDomainData(vadBuf);
    var s = 0; for (var i = 0; i < vadBuf.length; i++) s += vadBuf[i] * vadBuf[i];
    return Math.max(0, Math.min(100, Math.round((10 * Math.log10(s / vadBuf.length + 1e-12) + 70) * 2)));
  }
  var meterAt = 0, meterPeak = 0, meterTimer = 0, meterCfg = null;
  function meter(cfg) {   // live preview in the settings (the plugin shows it while its page is open)
    var l = micLevel(); meterPeak = Math.max(meterPeak * 0.8, l);
    if (Date.now() - meterAt < 30) return;   // (about 30 a second - at 10 it stuttered)
    meterAt = Date.now();
    vadLevel = cfg.vad || 0;   // (the settings preview: the voice activation runs too - the bar is green exactly when it would send)
    loopUpdate(cfg);
    post({ type: "meter", level: Math.round(meterPeak), on: l >= 0 && (vadNode || vadTimer ? vad.open : meterPeak > (cfg.vad || 0)), err: micError && micError !== "pending" ? micError : "" });
  }
  // ---------------------------------------------------------------- voice activation (it cut off in short pauses
  // between words and let noise through). It used to look at 11 ms of sound ten times a second - now it hears everything:
  //  - every 10 ms the loudness of the speech band (150 .. 3800 Hz: no hum, rumble, hiss) - an AudioWorklet, else a 10 ms timer
  //  - a noise floor that follows the room (fan, PC) slowly upwards and at once downwards; speech must stand out of it (+9 dB)
  //  - opening needs 4 loud frames in a row that stay near their peak (40 ms: a click or a knock alone does not open it)
  //  - closing: 6 dB lower than opening (hysteresis) and only after VAD_HOLD ms of quiet - pauses between words stay open
  //  - what is sent runs VAD_PREROLL later than what it hears, so the first syllable is not cut off
  // Sets the microphone track itself (not only at the plugin's 10 ticks a second).
  var VAD_HOLD = 700, VAD_PREROLL = 0.1, vadMuted = false;
  var vadBuf = null, vadNode = null, vadTimer = 0, vadFilt = null, vadMode = false, vadLevel = 50;
  var vad = { floor: -60, open: false, until: 0, hits: 0, peak: -90 };
  var VAD_WORKLET = "class V extends AudioWorkletProcessor{constructor(){super();this.s=0;this.n=0;this.f=Math.round(sampleRate/100);}" +
    "process(i){var c=i[0]&&i[0][0];if(c){for(var k=0;k<c.length;k++)this.s+=c[k]*c[k];this.n+=c.length;if(this.n>=this.f){this.port.postMessage(this.s/this.n);this.s=0;this.n=0;}}return true;}}" +
    "registerProcessor('mxb-vad',V);";
  function vadFrame(ms) {   // one 10 ms frame: mean square of the speech band
    var db = 10 * Math.log10(ms + 1e-12), now = Date.now();
    if (db < vad.floor) vad.floor += (db - vad.floor) * 0.3;          // (quieter: follows at once)
    else if (!vad.open) vad.floor += 0.01;                             // (louder: about 1 dB a second, never while talking)
    vad.floor = Math.max(-90, Math.min(-25, vad.floor));
    var need = -70 + vadLevel * 0.5;                                   // the setting: 0 -> -70 dB, 100 -> -20 dB
    var thr = vad.open ? Math.max(need - 6, vad.floor + 5) : Math.max(need, vad.floor + 9);
    if (db > thr) {
      vad.peak = vad.hits ? Math.max(vad.peak, db) : db; vad.hits++;
      // (opens on sound that stays: a knock / click is a spike that falls at once - after 40 ms it is far below its peak)
      // (noise filter "Strong": 8 frames = 80 ms within 8 dB of the peak - a clap and its echo do not open it)
      if (vad.open || (vad.hits >= (fx.filter >= 2 ? 8 : 4) && db > vad.peak - (fx.filter >= 2 ? 8 : 12))) { vad.open = true; vad.until = now + VAD_HOLD; }
    } else vad.hits = 0;
    if (vad.open && now > vad.until) vad.open = false;
    if (vadMode && micTrack && micTrack.enabled !== (vad.open && !vadMuted)) { micTrack.enabled = vad.open && !vadMuted; }
  }
  function vadStart(a) {
    vadStop();
    vadFilt = [a.createBiquadFilter(), a.createBiquadFilter()];
    vadFilt[0].type = "highpass"; vadFilt[0].frequency.value = 150;
    vadFilt[1].type = "lowpass"; vadFilt[1].frequency.value = 3800;
    micGain.connect(vadFilt[0]); vadFilt[0].connect(vadFilt[1]);
    var fallback = function () {   // (no AudioWorklet: the analyser every 10 ms - 1024 samples cover the gap)
      var an = a.createAnalyser(); an.fftSize = 1024; vadFilt[1].connect(an); var buf = new Float32Array(an.fftSize);
      vadTimer = setInterval(function () { an.getFloatTimeDomainData(buf); var s = 0; for (var i = 0; i < buf.length; i++) s += buf[i] * buf[i]; vadFrame(s / buf.length); }, 10);
    };
    if (!a.audioWorklet || !window.AudioWorkletNode) { fallback(); return; }
    var url = URL.createObjectURL(new Blob([VAD_WORKLET], { type: "application/javascript" }));
    a.audioWorklet.addModule(url).then(function () {
      if (!vadFilt) return;
      vadNode = new AudioWorkletNode(a, "mxb-vad", { numberOfInputs: 1, numberOfOutputs: 0 });
      vadNode.port.onmessage = function (e) { vadFrame(+e.data || 0); };
      vadFilt[1].connect(vadNode);
    }).catch(function (e) { log("voice activation: worklet failed (" + (e && e.name || e) + ") - timer"); if (vadFilt) fallback(); });
  }
  function vadStop() {
    if (vadTimer) { clearInterval(vadTimer); vadTimer = 0; }
    try { if (vadNode) { vadNode.port.onmessage = null; vadNode.disconnect(); } if (vadFilt) { vadFilt[0].disconnect(); vadFilt[1].disconnect(); } } catch (e) {}
    vadNode = null; vadFilt = null; vad.open = false; vad.hits = 0;
  }

  // ---------------------------------------------------------------- signalling
  function send(m) { if (ws && ws.readyState === 1) ws.send(JSON.stringify(m)); }
  function connect(url, token) {
    disconnect();
    wsUrl = url; wsToken = token; joined = false;
    try { ws = new WebSocket(url); } catch (e) { status("voice service address is invalid"); retryAt = Date.now() + 10000; return; }
    ws.onopen = function () { send({ type: "join", token: token }); };
    ws.onmessage = function (ev) { var m; try { m = JSON.parse(ev.data); } catch (e) { return; } onSignal(m); };
    ws.onclose = function (ev) { if (ws) { log("signalling closed: code " + (ev && ev.code) + (ev && ev.reason ? " (" + ev.reason + ")" : "") + (ev && ev.wasClean ? "" : ", not clean") + ", joined " + (joined ? "yes" : "no") + ", riders " + Object.keys(inRoom).length); ws = null; joined = false; closeAll(); retryAt = Date.now() + 5000; } };
    ws.onerror = function () {};
  }
  function disconnect() {
    if (ws) { var w = ws; ws = null; try { w.send(JSON.stringify({ type: "leave" })); } catch (e) {} try { w.close(); } catch (e) {} }
    joined = false; closeAll(); inRoom = {};
  }
  var inRoom = {};   // riders in the same voice room (from the service) - with or without a working WebRTC link
  function onSignal(m) {
    if (m.type === "welcome") { if (Array.isArray(m.ice) && m.ice.length) { ICE = m.ice; log("ice: " + m.ice.length + " server group(s)" + (hasTurn() ? " incl. TURN" : "") + ", " + (direct ? "direct connections allowed" : "relay only")); }
      if (!direct && !hasTurn()) log("relay only, but the voice service sent no relay (TURN) server - no link can start");
      joined = true; me = m.you; inRoom = {}; post({ type: "me", num: me }); (m.peers || []).forEach(function (n) { inRoom[n] = 1; call(n); }); }
    else if (m.type === "peer-join") { inRoom[m.num] = 1; /* they call us */ }
    else if (m.type === "peer-leave") { delete inRoom[m.num]; closePeer(m.num); }
    else if (m.type === "signal") onPeerSignal(m.from, m.data || {});
    else if (m.type === "error") { log("signalling error from the voice service: " + m.error); status("voice service: " + m.error); retryAt = Date.now() + 30000; disconnect(); }
  }

  // ---------------------------------------------------------------- peers
  function peer(num, caller) {
    if (peers[num]) return peers[num];
    var a = audio();
    var p = { num: num, pc: new RTCPeerConnection({ iceServers: ICE, iceTransportPolicy: direct ? "all" : "relay" }), connected: false, micAdded: false, el: null, src: null,
              panner: a.createPanner(), gain: a.createGain() };
    p.panner.panningModel = "HRTF"; p.panner.distanceModel = "linear"; p.panner.refDistance = 3; p.panner.maxDistance = 60; p.panner.rolloffFactor = 1;
    p.panner.connect(p.gain); p.gain.connect(a.destination); p.gain.gain.value = 0;
    p.an = a.createAnalyser(); p.an.fftSize = 512; p.gain.connect(p.an); p.g = 0;   // (after the gain: only who is heard counts as speaking)
    p.pc.onicecandidate = function (e) { var c = e.candidate && safeCand(e.candidate); if (c) send({ type: "signal", to: num, data: { candidate: c } }); };
    p.pc.onconnectionstatechange = function () {
      p.connected = p.pc.connectionState === "connected";
      if (p.connected) { p.stSent = ""; sendState(); }   // (tell the new peer whether our microphone is on)
      if (p.pc.connectionState === "failed") {   // (e.g. a strict NAT without a relay): the list shows "no connection"; the
        log("connection to #" + num + " failed"); closePeer(num);   // higher number tries again after 15 s (not both at once)
        if (me > num) setTimeout(function () { if (joined && inRoom[num] && !peers[num]) call(num); }, 15000);
      }
    };
    p.pc.ontrack = function (e) {
      var s = e.streams && e.streams[0] ? e.streams[0] : new MediaStream([e.track]);
      if (!p.el) { p.el = new Audio(); p.el.muted = true; }   // (Chromium: a remote stream only flows into Web Audio while a media element plays it)
      p.el.srcObject = s; p.el.play().catch(function () {});
      if (p.src) try { p.src.disconnect(); } catch (x) {}
      p.src = audio().createMediaStreamSource(s); p.src.connect(p.panner);
      if (!p.raw) { p.raw = audio().createAnalyser(); p.raw.fftSize = 512; } p.src.connect(p.raw);   // (the noise guard: what he sends, at full level)
    };
    peers[num] = p;
    if (caller) { p.tx = p.pc.addTransceiver("audio", { direction: "sendrecv" }); addMic(p); }   // (the called side takes the transceiver of the offer)
    return p;
  }
  function call(num) {
    var p = peer(num, true);
    p.pc.createOffer().then(function (o) { return p.pc.setLocalDescription(o); })
      .then(function () { send({ type: "signal", to: num, data: { sdp: safeSdp(p.pc.localDescription) } }); })
      .catch(function (e) { log("offer to #" + num + ": " + e); });
  }
  // a short status for the voice service's admin view (never any sound): the rider's name (with the race number and Steam ID
  // the service has from the room token - so abuse can be reported), plugin version, settings, how many links work and how
  // good they are - every 10 s or when it changes
  var statLast = "", statAt = 0, quality = { rtt: 0, loss: 0, relay: 0 }, qualityAt = 0;
  // usage of the relays (the voice service's admin view adds it up per month - the Cloudflare TURN allowance): bytes through OUR OWN
  // relay only (the other side reports its own), split Cloudflare / the service's own TURN, and link time relayed / direct. Sent as
  // the amounts since the last status, then reset. Numbers only.
  var usage = { cf: 0, own: 0, rs: 0, ds: 0 };
  function sampleQuality() {   // round trip time and packet loss over all working links (WebRTC statistics), every 10 s
    var el = qualityAt ? (Date.now() - qualityAt) / 1000 : 0;
    if (Date.now() - qualityAt < 10000) return; qualityAt = Date.now();
    if (el > 60) el = 10;   // (after a pause: no made-up link time)
    var list = Object.keys(peers).map(function (k) { return peers[k]; }).filter(function (p) { return p.connected && p.pc && p.pc.getStats; });
    var rtt = [], lost = 0, got = 0, relay = 0;
    Promise.all(list.map(function (p) {
      return p.pc.getStats().then(function (r) {
        var pair = null, cands = {};
        r.forEach(function (s) {
          if (s.type === "candidate-pair" && s.nominated && s.state === "succeeded") pair = s;
          if (s.type === "local-candidate" || s.type === "remote-candidate") cands[s.id] = s;
          if (s.type === "inbound-rtp" && s.kind === "audio") {
            lost += Math.max(0, s.packetsLost || 0); got += s.packetsReceived || 0;
            // this rider's link over the last sample: 0 good, 1 fair, 2 poor (the voice list shows poor with the connection icon)
            var pl = Math.max(0, (s.packetsLost || 0) - (p.qLost || 0)), pg = Math.max(0, (s.packetsReceived || 0) - (p.qGot || 0));
            p.qLost = s.packetsLost || 0; p.qGot = s.packetsReceived || 0; p.lossPct = pl + pg ? 100 * pl / (pl + pg) : 0;
          }
        });
        p.rttMs = pair && pair.currentRoundTripTime != null ? pair.currentRoundTripTime * 1000 : 0;
        p.q = p.lossPct >= 10 || p.rttMs >= 500 ? 2 : p.lossPct >= 3 || p.rttMs >= 250 ? 1 : 0;
        if (pair && pair.currentRoundTripTime != null) rtt.push(pair.currentRoundTripTime * 1000);
        var lc = pair && cands[pair.localCandidateId], rc = pair && cands[pair.remoteCandidateId];
        var relayed = (lc && lc.candidateType === "relay") || (rc && rc.candidateType === "relay");
        if (relayed) relay++;
        if (el > 0) { if (relayed) usage.rs += el; else usage.ds += el; }
        if (pair && lc && lc.candidateType === "relay") {   // our own allocation: what went through it since the last sample
          var b = (pair.bytesSent || 0) + (pair.bytesReceived || 0), d = b - (p.usedBytes || 0);
          if (d > 0 && d < 5e7) { if (/cloudflare/i.test(String(lc.url || ""))) usage.cf += d; else usage.own += d; }
          p.usedBytes = b;
        } else p.usedBytes = pair ? (pair.bytesSent || 0) + (pair.bytesReceived || 0) : 0;
      }).catch(function () {});
    })).then(function () {
      quality = { rtt: rtt.length ? Math.round(rtt.reduce(function (a, b) { return a + b; }, 0) / rtt.length) : 0,
                  loss: got + lost ? Math.round(1000 * lost / (got + lost)) / 10 : 0, relay: relay };
      var worst = list.reduce(function (a, p) { return Math.max(a, p.lossPct || 0); }, 0);
      qNow = { rtt: quality.rtt, loss: Math.round(worst * 10) / 10 };   // (for the plugin's settings page: the worst link's loss now)
    });
  }
  function stat(t, cfg) {
    if (!joined) return;
    sampleQuality();
    var links = Object.keys(peers).filter(function (k) { return peers[k].connected; }).length;
    var m = { type: "stat", ver: (t.me && t.me.ver) || "", name: (t.me && t.me.name) || "", mic: !!myMic, tx: !!(micTrack && micTrack.enabled), mode: cfg.mode | 0, range: cfg.range | 0,
              links: links, rtt: quality.rtt, loss: quality.loss, relay: quality.relay, direct: direct ? 1 : 0, filter: cfg.filter | 0 }, j = JSON.stringify(m);
    if ((j !== statLast && Date.now() - statAt >= 1000) || Date.now() - statAt > 10000) {   // (at most once a second)
      statLast = j; statAt = Date.now();
      if (usage.cf || usage.own || usage.rs || usage.ds) { m.use = { cf: Math.round(usage.cf), own: Math.round(usage.own), rs: Math.round(usage.rs), ds: Math.round(usage.ds) }; usage = { cf: 0, own: 0, rs: 0, ds: 0 }; }
      send(m);
    }
  }
  // our microphone state to the peers (signalling relay, {st:{mic}}): their voice list shows "microphone off"
  // + our voice range (TrackTalk's API for other plugins - e.g. MXBMRP3's map draws each rider's talk radius)
  var myMic = null, myRange = 0, stAt = 0;
  function sendState() {
    if (myMic === null) return;
    Object.keys(peers).forEach(function (k) { var p = peers[k]; var j = (myMic ? "1" : "0") + "|" + myRange;
      if (p.connected && (p.stSent !== j || Date.now() - stAt > 15000)) { p.stSent = j; send({ type: "signal", to: p.num, data: { st: { mic: myMic, range: myRange } } }); } });
    if (Date.now() - stAt > 15000) stAt = Date.now();
  }
  function onPeerSignal(from, d) {
    if (d && d.st) { var q = peers[from]; if (q) { q.micOff = !d.st.mic; var rg = +d.st.range; q.range = rg >= 1 && rg <= 1000 ? Math.round(rg) : 0; } return; }
    var p = peer(from, false);
    if (d.sdp) {
      p.pc.setRemoteDescription(d.sdp).then(function () {
        if (d.sdp.type === "offer" && !p.tx) { p.tx = p.pc.getTransceivers()[0]; if (p.tx) { p.tx.direction = "sendrecv"; addMic(p); } }
        if (d.sdp.type === "offer") return p.pc.createAnswer().then(function (a) { return p.pc.setLocalDescription(a); })
          .then(function () { send({ type: "signal", to: from, data: { sdp: safeSdp(p.pc.localDescription) } }); });
      }).catch(function (e) { log("signal from #" + from + ": " + e); });
    } else if (d.candidate) p.pc.addIceCandidate(d.candidate).catch(function () {});
  }
  function closePeer(num) {
    var p = peers[num]; if (!p) return; delete peers[num];
    try { p.pc.close(); } catch (e) {}
    try { p.src && p.src.disconnect(); p.gain.disconnect(); p.panner.disconnect(); p.an.disconnect(); } catch (e) {}
    if (p.el) { p.el.srcObject = null; }
  }
  function closeAll() { Object.keys(peers).forEach(closePeer); }

  // ---------------------------------------------------------------- 3D sound from the game's positions
  // Positions with a short hold (an idea of Thomas / MXBMRP3): a rider missing from the game's position list for a
  // moment (a hitch of the game's own netcode) is not muted - his last position is kept for up to HOLD_MS and carried on with his
  // speed and direction (at most MAX_EXTRA_MS of it), then he is gone. The game's positions come ten times a second.
  var HOLD_MS = 1500, MAX_EXTRA_MS = 600, tracks = {};
  function track(list) {
    var now = Date.now();
    list.forEach(function (q) {
      var o = tracks[q[0]], n = { x: q[1], y: q[2], z: q[3], yaw: q[4], t: now, vx: 0, vy: 0, vz: 0 };
      if (o) {
        var dt = (now - o.t) / 1000;
        if (dt > 0.02 && dt < 1) { var k = 0.5;   // (smoothed - one odd sample does not throw him away)
          n.vx = o.vx * (1 - k) + (q[1] - o.x) / dt * k; n.vy = o.vy * (1 - k) + (q[2] - o.y) / dt * k; n.vz = o.vz * (1 - k) + (q[3] - o.z) / dt * k;
        } else { n.vx = o.vx; n.vy = o.vy; n.vz = o.vz; }
      }
      tracks[q[0]] = n;
    });
    Object.keys(tracks).forEach(function (k) { if (now - tracks[k].t > 5000) delete tracks[k]; });
  }
  function posOf(num, byNum) {   // [num, x, y, z, yaw]: the game's, else the held one (carried on), else null
    if (byNum[num]) return byNum[num];
    var o = tracks[num]; if (!o) return null;
    var age = Date.now() - o.t; if (age > HOLD_MS) return null;
    var e = Math.min(age, MAX_EXTRA_MS) / 1000;
    return [num, o.x + o.vx * e, o.y + o.vy * e, o.z + o.vz * e, o.yaw];
  }
  function place(t) {
    if (!ctx) return;
    var byNum = {}; (t.pos || []).forEach(function (q) { byNum[q[0]] = q; });
    track(t.pos || []);
    var all = Object.keys(tracks).map(Number).map(function (n) { return posOf(n, byNum); }).filter(Boolean);
    var mine = posOf(me, byNum), L = ctx.listener, cfg = t.cfg, now = ctx.currentTime;
    if (mine) {
      var yaw = mine[4] * Math.PI / 180, fx = Math.sin(yaw), fz = -Math.cos(yaw);
      if (L.positionX) { L.positionX.setTargetAtTime(mine[1], now, 0.05); L.positionY.setTargetAtTime(mine[2], now, 0.05); L.positionZ.setTargetAtTime(-mine[3], now, 0.05);
        L.forwardX.setTargetAtTime(fx, now, 0.05); L.forwardY.setTargetAtTime(0, now, 0.05); L.forwardZ.setTargetAtTime(fz, now, 0.05);
        L.upX.setTargetAtTime(0, now, 0.05); L.upY.setTargetAtTime(1, now, 0.05); L.upZ.setTargetAtTime(0, now, 0.05); }
      else { L.setPosition(mine[1], mine[2], -mine[3]); L.setOrientation(fx, 0, fz, 0, 1, 0); }
    }
    inRange = [];
    if (mine) all.forEach(function (q) {
      if (q[0] === me) return;
      var dx = q[1] - mine[1], dy = q[2] - mine[2], dz = q[3] - mine[3], d = Math.sqrt(dx * dx + dy * dy + dz * dz);
      if (d <= cfg.range) inRange.push({ num: q[0], d: d });
    });
    Object.keys(peers).forEach(function (k) {
      // the range belongs to the one who SPEAKS: "10 m" = only riders within 10 m hear me. A rider is heard within HIS range (he tells
      // it with {st}); unknown (an older version) -> our own
      var p = peers[k], q = posOf(+k, byNum), g = 0, d = -1, hisRange = p.range || cfg.range;
      p.panner.maxDistance = Math.max(10, hisRange);
      if (q && mine) {
        var dx = q[1] - mine[1], dy = q[2] - mine[2], dz = q[3] - mine[3]; d = Math.sqrt(dx * dx + dy * dy + dz * dz);
        if (d <= hisRange && !cfg.muteAll) g = cfg.volume / 100 * (cfg.vols && cfg.vols[p.num] != null ? cfg.vols[p.num] : 100) / 100;   // (volume per rider)
        if (p.noisyUntil > Date.now()) g = 0;   // (the noise guard muted him)
        p.dist = d;
        if (p.panner.positionX) { p.panner.positionX.setTargetAtTime(q[1], now, 0.05); p.panner.positionY.setTargetAtTime(q[2], now, 0.05); p.panner.positionZ.setTargetAtTime(-q[3], now, 0.05); }
        else p.panner.setPosition(q[1], q[2], -q[3]);
      } else if (!mine && !cfg.muteAll) g = 0;   // (no positions - e.g. in the pits menu: nothing heard)
      p.gain.gain.setTargetAtTime(g, now, 0.08); p.g = g;
      // sending (less upload on full servers): only to riders within OUR range (they would not hear us anyway); unknown position = send.
      // Margin: on within range + 10 m, off beyond range + 20 m (no flapping at the edge)
      if (p.tx && p.micAdded === true && micTrack) {
        var want = p.sendOn !== false;
        if (d < 0) want = true;
        else if (d <= cfg.range + 10) want = true;
        else if (d > cfg.range + 20) want = false;
        if (loopOn) want = false;   // ("Hear yourself": the test is only for you)
        if (want !== (p.sendOn !== false)) { p.sendOn = want; p.tx.sender.replaceTrack(want ? micTrack : null).catch(function () {}); }
      }
    });
  }

  // ---------------------------------------------------------------- noise guard (owner 2026-12-16): voice has pauses - a microphone
  // that stays loud without any pause for 20 s sends noise (a fan, a stuck key, someone jamming). Own microphone: nothing goes out until
  // it was quiet for 2 s. Another rider: he is muted for you for 60 s (also against a changed plugin that ignores its own guard).
  var GUARD_LOUD = -38, GUARD_QUIET = -48, GUARD_RUN = 20000, GUARD_DIP = 300, guardBuf = null;
  function rmsDb(an) { if (!guardBuf) guardBuf = new Float32Array(512); an.getFloatTimeDomainData(guardBuf); var s2 = 0; for (var i = 0; i < guardBuf.length; i++) s2 += guardBuf[i] * guardBuf[i]; return 10 * Math.log10(s2 / guardBuf.length + 1e-12); }
  // one meter's state {since: loud since, dip: quiet since} -> true while it has been loud without a pause for GUARD_RUN
  function guardStep(g, db, now) {
    if (db < GUARD_QUIET) { if (!g.dip) g.dip = now; if (now - g.dip >= GUARD_DIP) g.since = 0; }
    else { g.dip = 0; if (db >= GUARD_LOUD && !g.since) g.since = now; }
    return !!g.since && now - g.since >= GUARD_RUN;
  }
  var ownGuard = { since: 0, dip: 0, on: false, quietAt: 0 };
  function guardOwn(sending) {   // -> true: hold the microphone back
    var now = Date.now();
    if (!micAnalyser) { ownGuard.since = 0; ownGuard.on = false; return false; }
    var db = rmsDb(micAnalyser);
    if (ownGuard.on) {   // released after 2 s of quiet
      if (db < GUARD_QUIET) { if (!ownGuard.quietAt) ownGuard.quietAt = now; if (now - ownGuard.quietAt >= 2000) { ownGuard.on = false; ownGuard.since = 0; log("noise guard: own microphone quiet again - sending"); } }
      else ownGuard.quietAt = 0;
      return ownGuard.on;
    }
    if (sending && guardStep(ownGuard, db, now)) { ownGuard.on = true; ownGuard.quietAt = 0; log("noise guard: own microphone loud without a pause for 20 s - held back"); }
    if (!sending) ownGuard.since = 0;
    return ownGuard.on;
  }
  function guardPeers() {
    var now = Date.now();
    Object.keys(peers).forEach(function (k) {
      var p = peers[k]; if (!p.raw || !p.connected) return;
      p.guard = p.guard || { since: 0, dip: 0 };
      if (guardStep(p.guard, rmsDb(p.raw), now) && !(p.noisyUntil > now)) { p.noisyUntil = now + 60000; p.guard.since = 0; log("noise guard: #" + p.num + " loud without a pause for 20 s - muted for 60 s"); }
    });
  }

  // ---------------------------------------------------------------- for the overlay: who speaks, am I heard, connection
  var hudLast = "", hudAt = 0, anBuf = null, spokeAt = {}, inRange = [];
  function speaking(p) {
    if (!p.an || p.g <= 0) return false;
    if (!anBuf) anBuf = new Float32Array(512);
    p.an.getFloatTimeDomainData(anBuf);
    var sum = 0; for (var i = 0; i < anBuf.length; i++) sum += anBuf[i] * anBuf[i];
    var db = 10 * Math.log10(sum / anBuf.length + 1e-12);
    if (db > -50) spokeAt[p.num] = Date.now();
    return Date.now() - (spokeAt[p.num] || 0) < 400;   // (hold 0.4 s - no flicker between words)
  }
  function hud(conn, talking) {   // conn: 0 off, 1 waiting / connecting, 2 connected
    var sp = [], near = 0, heard = [];
    Object.keys(peers).forEach(function (k) { var p = peers[k]; if (p.connected && p.g > 0) { near++; if (speaking(p)) sp.push(p.num); } });
    // the voice list: every rider within your range, closest first - status 1 in voice, 2 in voice with the microphone off, 0 no TrackTalk
    if (conn === 2) inRange.slice().sort(function (a, b) { return a.d - b.d; }).forEach(function (r) {
      var p = peers[r.num], st = p && p.connected ? (p.micOff || p.noisyUntil > Date.now() ? 2 : 1) : inRoom[r.num] ? 3 : 0;   // 3: in voice, no link (yet)
      heard.push([r.num, st === 1 && speaking(p) ? 1 : 0, st, p && p.connected ? p.q || 0 : 0]);   // (4th: link 0 good, 1 fair, 2 poor)
    });
    // every rider in the voice room (the plugin's API): [num, status 1 voice / 2 microphone off / 3 no link yet, speaking (heard), range m (0 = unknown)]
    var riders = Object.keys(inRoom).map(Number).filter(function (n) { return n !== me; }).slice(0, 64).map(function (n) {
      var p = peers[n], s = p && p.connected ? (p.micOff ? 2 : 1) : 3;
      return [n, s, s === 1 && p && p.g > 0 && speaking(p) ? 1 : 0, p && p.range ? p.range : 0];
    });
    var m = { type: "hud", conn: conn, talking: !!talking, near: near, speaking: sp, heard: heard.slice(0, 12), room: Object.keys(inRoom).map(Number).filter(function (n) { return n !== me; }), riders: riders }, j = JSON.stringify(m);
    if (j !== hudLast || Date.now() - hudAt > 1000) { hudLast = j; hudAt = Date.now(); post(m); }
  }

  // ---------------------------------------------------------------- the own local IP stays private
  // Peer to peer shows the public address to the riders in the room (documented); addresses inside the home network never leave
  // the PC: candidates with a private / link-local / loopback address are not sent, and the "related address" of the public
  // candidates (the local IP behind the router) is blanked. With the microphone allowed, the WebView would show the raw local IPs.
  function privIp(a) {
    a = String(a || "").toLowerCase(); if (!a) return true;
    if (/\.local$/.test(a)) return false;   // (an mDNS name - no address)
    var m = /^(\d+)\.(\d+)\.\d+\.\d+$/.exec(a);
    if (m) { var x = +m[1], y = +m[2]; return x === 10 || x === 127 || x === 0 || (x === 172 && y >= 16 && y < 32) || (x === 192 && y === 168) || (x === 169 && y === 254) || (x === 100 && y >= 64 && y < 128); }
    if (a.indexOf(":") >= 0) return a === "::1" || /^fe[89ab]/.test(a) || /^f[cd]/.test(a) || /^::ffff:/.test(a);
    return true;
  }
  function cleanLine(line) {   // one "candidate:..." line -> the line to send, or "" to drop it
    var f = String(line).replace(/^a=/, "").split(" "); if (f.length < 8) return "";
    if (privIp(f[4])) return "";
    for (var i = 8; i + 1 < f.length; i += 2) { if (f[i] === "raddr") f[i + 1] = /:/.test(f[i + 1]) ? "::" : "0.0.0.0"; else if (f[i] === "rport") f[i + 1] = "0"; }
    return f.join(" ");
  }
  function safeCand(c) {
    var line = cleanLine(c.candidate); if (!line) return null;
    return { candidate: line, sdpMid: c.sdpMid, sdpMLineIndex: c.sdpMLineIndex, usernameFragment: c.usernameFragment };
  }
  function safeSdp(d) {
    if (!d || !d.sdp) return d;
    var out = d.sdp.split(/\r\n/).map(function (l) { if (!/^a=candidate:/.test(l)) return l; var c = cleanLine(l); return c ? "a=" + c : null; })
      .filter(function (l) { return l !== null; }).join("\r\n");
    return { type: d.type, sdp: out };
  }
  // ---------------------------------------------------------------- the plugin's tick
  function onTick(t) {
    lastTick = t;
    var cfg = t.cfg || {};
    takeFx(cfg);
    loopOn = !!(t.loop && t.preview);   // (only while the settings page is open)
    if (!loopOn && micLoop) micLoop.gain.setTargetAtTime(0, ctx.currentTime, 0.02);
    if ((cfg.micDevice || "") !== micWant) { micWant = cfg.micDevice || ""; if (micStream) restartMic(); }   // (another device chosen)
    if (t.preview && cfg.enabled && cfg.mode !== 3) {
      audio(); startMic(); if (micGain) micGain.gain.value = (cfg.mic || 0) / 100; meter(cfg);
      meterCfg = cfg; if (!meterTimer) meterTimer = setInterval(function () { if (meterCfg) meter(meterCfg); }, 33);
    } else if (meterTimer) { clearInterval(meterTimer); meterTimer = 0; meterCfg = null; }
    else if (!t.inEvent || !cfg.enabled || cfg.mode === 3) stopMic();
    if (!cfg.enabled) { disconnect(); status("Off"); hud(0, false); diagWhy("off"); return; }
    if (!t.inEvent) { disconnect(); status("Waiting for a multiplayer server"); hud(1, false); diagWhy("no event (pits menu / not on a server)"); return; }
    if (!t.room || !t.room.token) { disconnect(); status("Finding the room of this server ..."); hud(1, false); diagWhy("no room token - disconnected"); return; }
    audio();
    if (cfg.mode !== 3) startMic();
    if (!!cfg.direct !== direct) {   // the setting changed: every link again with the new policy
      direct = !!cfg.direct; log("connections: " + (direct ? "direct allowed" : "relay only"));
      if (ws) { disconnect(); retryAt = 0; }
    }
    var token = t.room.token, r = "";
    try { r = JSON.parse(atob(token.split(".")[0].replace(/-/g, "+").replace(/_/g, "/"))).room || ""; } catch (e) {}
    if (!ws || wsUrl !== cfg.server || (r && r !== room)) {
      if (Date.now() >= retryAt) { room = r; connect(cfg.server, token); }
    } else if (token !== wsToken && joined) { wsToken = token; send({ type: "refresh", token: token }); }   // (tokens live 10 min, a new one every minute)
    if (micGain) micGain.gain.value = (cfg.mic || 0) / 100;
    vadLevel = cfg.vad || 0; vadMuted = !!cfg.muted;
    if (vadMode !== (cfg.mode === 1)) { vadMode = cfg.mode === 1; if (micDelay) micDelay.delayTime.value = vadMode ? VAD_PREROLL : 0; }   // (pre-roll only for the voice activation)
    var wantTx = !cfg.muted && (cfg.mode === 2 || (cfg.mode === 0 && !!t.ptt) || (cfg.mode === 1 && (vadNode || vadTimer ? vad.open : false)));   // (muted: Ctrl+M - nothing goes out)
    var held = guardOwn(wantTx);
    if (micTrack) micTrack.enabled = wantTx && !held;
    guardPeers();
    place(t);
    var talking = micTrack && micTrack.enabled;
    myMic = !!cfg.enabled && cfg.mode !== 3 && !cfg.muted && !!micStream; myRange = +cfg.range || 0; sendState();   // (muted: the others see "microphone off")
    stat(t, cfg);
    status(micError && micError !== "pending" ? micError : held ? "Microphone held back - constant noise (check your microphone)" : !joined ? "Connecting to the voice service ..." : cfg.idle ? "Paused - TrackTalk works while riding" : cfg.away && cfg.mode !== 3 ? "Microphone paused - the game is not in front" : cfg.muted && cfg.mode !== 3 ? "Microphone muted" : talking ? "Talking" : "Connected");
    hud(joined ? 2 : 1, talking);
    diag(t, cfg);
    if (joined && me > 0 && Date.now() - meAt > 5000) { meAt = Date.now(); post({ type: "me", num: me }); }   // (the plugin: own race number - again after a new event)
  }
  var meAt = 0;
  // ---------------------------------------------------------------- diagnosis (tracktalk.log): every change of the state that decides
  // whether you are heard / hear others - room, connection, microphone, own position, per rider: link, heard, sending to him. The voice
  // activation is summed up every 10 s (how often it opened, how long it was open). No sound, no names - race numbers only.
  function diagWhy(w) { var k = "not connected: " + w; if (k !== diagLast) { diagLast = k; log("state: " + k); } }
  var diagLast = "", diagAt = 0, vadOpens = 0, vadOpenMs = 0, vadWas = false, vadSince = 0, diagNoPos = 0;
  function diag(t, cfg) {
    var now = Date.now(), byNum = {}; (t.pos || []).forEach(function (q) { byNum[q[0]] = 1; });
    var mine = me >= 0 && byNum[me] ? "pos" : me >= 0 && tracks[me] ? "held" : "nopos";
    var ps = Object.keys(peers).sort().map(function (k) { var q = peers[k];
      return "#" + k + ":" + (q.pc ? q.pc.connectionState.slice(0, 4) : "-") + (q.g > 0 ? "+hear" : "") + (q.sendOn === false ? "-send" : "") +
        (byNum[+k] ? "" : tracks[+k] ? "~held" : "~nopos") + (q.range ? "/r" + q.range : ""); }).join(" ");
    var key = "event=" + (t.inEvent ? 1 : 0) + " room=" + (t.room && t.room.token ? 1 : 0) + " ws=" + (ws ? ws.readyState : "-") + " joined=" + (joined ? 1 : 0) +
      " me=#" + me + "(" + mine + ") mode=" + cfg.mode + (cfg.muted ? " MUTED" : "") + " mic=" + (micStream ? (micError ? "err" : "on") : "off") + " range=" + cfg.range + " preview=" + (t.preview ? 1 : 0) +
      " riders=" + (t.pos || []).length + " peers=[" + ps + "]";
    var open = !!(micTrack && micTrack.enabled);
    if (open && !vadWas) { vadOpens++; vadSince = now; } else if (!open && vadWas) vadOpenMs += now - vadSince;
    vadWas = open;
    if (key !== diagLast) { diagLast = key; log("state: " + key); }
    if (now - diagAt >= 10000) {
      if (vadWas) { vadOpenMs += now - vadSince; vadSince = now; }
      if (vadOpens || vadOpenMs) log("sending: opened " + vadOpens + "x, open " + (vadOpenMs / 1000).toFixed(1) + " s of the last " + ((now - (diagAt || now)) / 1000).toFixed(0) + " s");
      vadOpens = 0; vadOpenMs = 0; diagAt = now;
    }
  }
  if (bridge && bridge.addEventListener) bridge.addEventListener("message", function (e) { var m = e.data; if (m && m.type === "tick") onTick(m); });
  window.PV = { onTick: onTick, peers: peers, track: track, guardStep: guardStep, posOf: function (n) { return posOf(n, {}); }, loopGain: function () { return micLoop ? micLoop.gain.value : -1; }, loopNode: function () { return micLoop; } };   // (tests)
  status("Starting ...");
})();
