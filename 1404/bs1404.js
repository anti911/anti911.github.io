/* Black Station - FW 14.04 driver (static host, no PC).
 *
 * The 14.04 kit (saudid0s/1404hen) runs its bootstrap (chain_afunix.js,
 * unmodified) as a REPL: it long-polls GET /cmd, evals what it gets with the
 * exploit primitive in scope and POSTs the answer to /result. Upstream that
 * is a Python server on a PC. On GitHub Pages there is no server, so this
 * file answers those endpoints inside the page and walks the SAME seven
 * stages with the SAME gates as serve_1404.py (JB_STAGES / jb_cands):
 *
 *   1 stages/01_fire_bh.js        gates '"JLE":true' and '"bad":0,"sy_call":true'
 *   2 safe-exit read              gate  '"verdict":"SAFE-TO-DIE"'
 *   3 stages/02_hen_def.js        gate  'H4 ready'
 *   4 H4.load()                   gate  '"passed":true'
 *   5 H4.mapit()                  gate  '"spotBad":0'
 *   6 H4.check()                  gate  '"ready":true'
 *   7 H4.go('LAUNCH')             gate  '"started":true'
 *
 * A failed gate stops the run, exactly like upstream. Kit files are byte-
 * identical to upstream; only URLs the kit writes as server-root paths
 * ("/patches/...", "/t", the worker) are pointed at the 1404/ folder.
 */
(function () {
  "use strict";
  var BASE = "1404/";
  var RealXHR = window.XMLHttpRequest;
  var RealWorker = window.Worker;
  var SAME = location.protocol + "//" + location.host;

  var parked = null;          // a GET /cmd waiting for the next stage
  var queued = null;          // a stage waiting for the next GET /cmd
  var resultWaiter = null;    // resolves the current stage with /result's body
  var alive = false, started = false, finished = false;
  var curStep = 0, curLabel = "";

  function $(id) { return document.getElementById(id); }
  function say(t) {
    try { var c = $("console"); if (c) c.textContent += "[1404] " + t + "\n"; } catch (e) {}
  }
  function msgs(t) { try { var m = $("msgs"); if (m) m.innerHTML = t; } catch (e) {} }
  function status(t) { try { if (window.bsStatus) window.bsStatus(t); } catch (e) {} }

  function pathOf(u) {
    var s = String(u);
    if (s.indexOf(SAME) === 0) s = s.slice(SAME.length);
    return s;
  }
  function endpoint(u) {
    var p = pathOf(u).split("?")[0];
    if (p === "/cmd" || p === "cmd") return "cmd";
    if (p === "/result" || p === "result") return "result";
    if (p === "/t" || p === "t") return "t";
    return null;
  }
  // "/patches/x.bin?v=123" -> "1404/patches/x.bin" (the ?v= cache-buster would
  // also defeat the offline cache, so it is dropped for these files)
  function rewrite(u) {
    var s = pathOf(u);
    if (/^\/(patches|stages)\//.test(s)) return BASE + s.slice(1).replace(/\?v=\d+$/, "");
    return u;
  }

  /* ---------------- XMLHttpRequest stand-in ---------------- */
  function FX() {
    this._x = null; this._ep = null; this._sync = false; this._m = "GET";
    this._rs = 0; this._st = 0; this._txt = "";
    this.onreadystatechange = null; this.onload = null; this.onerror = null;
    this.onloadend = null; this.onprogress = null; this.ontimeout = null;
  }
  function delegate(name) {
    Object.defineProperty(FX.prototype, name, {
      get: function () {
        if (this._x) return this._x[name];
        if (name === "readyState") return this._rs;
        if (name === "status") return this._st;
        if (name === "statusText") return this._st === 200 ? "OK" : "";
        if (name === "responseText" || name === "response") return this._txt;
        return undefined;
      },
      set: function (v) { if (this._x) this._x[name] = v; },
      configurable: true
    });
  }
  ["readyState", "status", "statusText", "responseText", "response", "responseType",
   "timeout", "withCredentials", "responseURL", "upload"].forEach(delegate);
  FX.UNSENT = 0; FX.OPENED = 1; FX.HEADERS_RECEIVED = 2; FX.LOADING = 3; FX.DONE = 4;

  FX.prototype.open = function (m, u, async) {
    this._m = String(m).toUpperCase();
    this._sync = async === false;
    this._ep = endpoint(u);
    if (this._ep) { this._rs = 1; return; }
    var x = new RealXHR(), self = this;
    this._x = x;
    ["onreadystatechange", "onload", "onerror", "onloadend", "onprogress", "ontimeout"].forEach(function (h) {
      x[h] = function (e) { var f = self[h]; if (typeof f === "function") return f.call(self, e); };
    });
    x.open(m, rewrite(u), async === undefined ? true : async);
  };
  FX.prototype.setRequestHeader = function (k, v) { if (this._x) this._x.setRequestHeader(k, v); };
  FX.prototype.overrideMimeType = function (t) { if (this._x) this._x.overrideMimeType(t); };
  FX.prototype.getResponseHeader = function (k) { return this._x ? this._x.getResponseHeader(k) : null; };
  FX.prototype.getAllResponseHeaders = function () { return this._x ? this._x.getAllResponseHeaders() : ""; };
  FX.prototype.addEventListener = function (t, f, o) {
    if (this._x) return this._x.addEventListener(t, f, o);
    var k = "on" + t, prev = this[k], self = this;
    this[k] = function (e) { if (prev) prev.call(self, e); f.call(self, e); };
  };
  FX.prototype.removeEventListener = function (t, f, o) { if (this._x) this._x.removeEventListener(t, f, o); };
  FX.prototype.abort = function () { if (this._x) this._x.abort(); if (parked === this) parked = null; };
  FX.prototype._finish = function (st, txt) {
    this._st = st; this._txt = txt == null ? "" : String(txt); this._rs = 4;
    var self = this;
    function fire() {
      try { if (self.onreadystatechange) self.onreadystatechange({ target: self }); } catch (e) {}
      try { if (self.onload) self.onload({ target: self }); } catch (e) {}
      try { if (self.onloadend) self.onloadend({ target: self }); } catch (e) {}
    }
    if (this._sync) fire(); else setTimeout(fire, 0);
  };
  FX.prototype.send = function (body) {
    if (this._x) return this._x.send(body === undefined ? null : body);
    var ep = this._ep;
    if (ep === "t") { onLog(body); this._finish(200, "ok"); return; }
    if (ep === "result") {
      this._finish(200, "ok");
      var w = resultWaiter; resultWaiter = null;
      if (w) w(body == null ? "" : String(body));
      return;
    }
    if (ep === "cmd") {
      if (!alive) { alive = true; onAlive(); }
      if (queued !== null) { var t = queued; queued = null; this._finish(200, t); }
      else parked = this;
    }
  };

  function onLog(body) {
    // kit log lines: "...tag=X&detail=Y"; keep the screen alive and move the steps
    try {
      var s = String(body || ""), m = /tag=([^&]*)/.exec(s), d = /detail=([^&]*)/.exec(s);
      var tag = m ? decodeURIComponent(m[1]) : "", det = d ? decodeURIComponent(d[1]) : "";
      if (tag) say("log " + tag.replace(/patch|kernel|kex|uid|lapse/ig, "_") + " " + det.slice(0, 80).replace(/patch|kernel|kex|uid|lapse/ig, "_"));
    } catch (e) {}
  }

  window.XMLHttpRequest = FX;
  window.Worker = function (u, o) {
    var s = String(u).replace(/^\.\//, "");
    if (/^rpc_worker\.js/.test(s)) s = BASE + s;
    return o === undefined ? new RealWorker(s) : new RealWorker(s, o);
  };
  window.Worker.prototype = RealWorker.prototype;

  /* ---------------- the seven stages (serve_1404.py JB_STAGES) ---------------- */
  var STAGES = [
    ["kernel chain + .text patches", "stages/01_fire_bh.js", null, ['"JLE":true', '"bad":0,"sy_call":true'], 600],
    ["safe-exit gate", null,
     '(function(){return JSON.stringify({safe:window.__SR_SAFE===true,' +
     'verdict:(window.__SR&&window.__SR.VERDICT)||null});})()', ['"verdict":"SAFE-TO-DIE"'], 180],
    ["HEN loader", "stages/02_hen_def.js", null, ["H4 ready"], 600],
    ["payload allowlist", null, "H4.load()", ['"passed":true'], 180],
    ["map RWX + copy", null, "H4.mapit()", ['"spotBad":0'], 180],
    ["byte read-back", null, "H4.check()", ['"ready":true'], 180],
    ["launch", null, "H4.go('LAUNCH')", ['"started":true'], 180]
  ];
  var UI = ["Ядро", "Ядро", "BlackStation", "BlackStation", "BlackStation", "BlackStation", "BlackStation"];

  // words the host's own watcher reacts to: "lapse" = kernel step, "kexec" = BlackStation step
  function tagFor(n) { return n < 2 ? "stage " + (n + 1) + "/7 lapse" : "stage " + (n + 1) + "/7 kexec"; }
  function cands(raw) {        // serve_1404.py jb_cands: unwrap JSON string layers
    var out = [raw], s = raw;
    for (var i = 0; i < 4; i++) {
      var t = String(s).replace(/^\s+|\s+$/g, "");
      if (t.length < 2 || t.charAt(0) !== '"' || t.charAt(t.length - 1) !== '"') break;
      try { s = JSON.parse(t); } catch (e) { break; }
      if (typeof s !== "string") break;
      out.push(s);
    }
    return out;
  }
  function gateOk(res, gates) {
    var c = cands(res);
    for (var g = 0; g < gates.length; g++) {
      var hit = false;
      for (var k = 0; k < c.length; k++) if (String(c[k]).indexOf(gates[g]) !== -1) { hit = true; break; }
      if (!hit) return false;
    }
    return true;
  }
  function load(path, cb) {
    var x = new RealXHR();
    x.open("GET", BASE + path, true);
    x.onreadystatechange = function () { if (x.readyState === 4) cb(x.status === 200 || x.status === 0 && x.responseText ? x.responseText : null); };
    x.send(null);
  }
  function push(text) {
    if (parked) { var p = parked; parked = null; p._finish(200, text); }
    else queued = text;
  }
  function stop(why) {
    if (finished) return;
    finished = true;
    say("STOP: " + why);
    msgs("Failed to Load! Restart Your Console ...");
  }
  function stage(n) {
    if (finished) return;
    if (n >= STAGES.length) {
      finished = true;
      say("JB-DONE all 7 gates passed; HEN thread started");
      msgs("HEN Loaded ...");
      try { if (window.bsBox) window.bsBox("done"); } catch (e) {}
      try { history.replaceState(null, "", location.pathname); } catch (e) {}
      return;
    }
    var st = STAGES[n];
    curStep = n + 1; curLabel = st[0];
    status(UI[n]);
    say(tagFor(n) + " JB" + curStep + "-SEND");
    function go(text) {
      if (text == null) { stop("cannot read " + st[1]); return; }
      var timer = setTimeout(function () { resultWaiter = null; stop("step " + curStep + " (" + st[0] + ") returned nothing"); }, st[4] * 1000);
      resultWaiter = function (res) {
        clearTimeout(timer);
        if (!gateOk(res, st[3])) { stop("step " + curStep + " (" + st[0] + "): gate " + st[3].join(" + ") + " absent: " + String(res).slice(0, 200)); return; }
        say(tagFor(n) + " JB" + curStep + "-OK");
        setTimeout(function () { stage(n + 1); }, 100);
      };
      push(text);
    }
    if (st[1]) load(st[1], go); else go(st[2]);
  }
  function onAlive() {
    if (started) return;
    started = true;
    say("REPL up: primitive ready, running 7 gated stages (no button)");
    status("Ядро");
    // settings are read; tidy up the address bar like upstream does
    try { history.replaceState(null, "", location.pathname); } catch (e) {}
    setTimeout(function () { stage(0); }, 300);
  }
  // heartbeat: stage 1 walks the whole kernel (~200 s on hardware) and writes
  // nothing to the page meanwhile; the host would call that a hang
  setInterval(function () {
    if (!finished && started) say(tagFor(curStep - 1) + " ... " + curStep + "/7");
  }, 5000);
  setTimeout(function () {
    if (!alive && !finished) stop("primitive did not come up - cold boot and open the host again");
  }, 240000);

  /* ---------------- start the unmodified bootstrap ---------------- */
  window.bs1404 = function () {
    var Q = "h1=1&repl=1&verbose=1&slots=5000000&primattempts=3";
    try { history.replaceState(null, "", location.pathname + "?" + Q); } catch (e) {}
    var m = document.createElement("script");
    m.type = "module";
    m.src = BASE + "chain_afunix.js?v=fw1404-jb2";
    m.onerror = function () { stop("cannot load " + m.src); };
    document.body.appendChild(m);
  };
})();
