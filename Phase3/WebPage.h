/*
 * Project : Wheel
 * File    : WebPage.h - the single-page webapp served by the AtomS3 Lite (Phase 3)
 *
 * One self-contained HTML document (inline CSS and JS, no external resources: the AP has no
 * internet). Kept in flash (PROGMEM) and sent with WebServer::send_P().
 * Layout and style follow the EscapeRoom-HALLtoRelay webapp.
 * UI text is in Portuguese (pt-PT); code comments are in English.
 *
 * API used (all JSON): GET /api/state, POST /api/settings (stab, rot, at in ms; slow 0|1),
 *                      POST /api/factory, POST /api/rotate (to=0|180),
 *                      POST /api/relay (on=0|1)
 */
#pragma once

#include <Arduino.h>

const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="pt-PT">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Wheel</title>
<style>
:root{--bg:#10151c;--card:#1a222d;--line:#2b3644;--txt:#e6edf3;--dim:#8b98a8;--ok:#3fb950;--err:#f85149;--acc:#58a6ff}
*{box-sizing:border-box}
body{margin:0;font:16px/1.4 system-ui,sans-serif;background:var(--bg);color:var(--txt)}
header{display:flex;align-items:center;justify-content:space-between;padding:10px 14px;background:var(--card);border-bottom:1px solid var(--line)}
header h1{font-size:1rem;margin:0}
#conn{font-size:.85rem;color:var(--dim)}
#conn::before{content:"";display:inline-block;width:.7em;height:.7em;border-radius:50%;margin-right:.4em;background:var(--err)}
#conn.on::before{background:var(--ok)}
nav{display:flex;border-bottom:1px solid var(--line)}
nav button{flex:1;padding:12px 4px;background:none;border:0;border-bottom:3px solid transparent;color:var(--dim);font:inherit;cursor:pointer}
nav button.sel{color:var(--txt);border-bottom-color:var(--acc)}
main{padding:12px;max-width:760px;margin:0 auto}
section{display:none}
section.sel{display:block}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;margin-bottom:12px}
.card h2{font-size:.95rem;margin:0 0 8px;color:var(--dim);font-weight:600}
.row{display:flex;justify-content:space-between;gap:8px;padding:3px 0;border-bottom:1px dashed var(--line)}
.row:last-child{border-bottom:0}
.row span:first-child{color:var(--dim)}
label{display:block;margin:10px 0 2px}
label small{color:var(--dim)}
label.chk{display:flex;align-items:center;gap:10px;margin:14px 0 4px}
label.chk input{width:22px;height:22px}
input[type=number]{width:100%;padding:10px;background:var(--bg);color:var(--txt);border:1px solid var(--line);border-radius:6px;font:inherit}
button.act{padding:10px 16px;border:0;border-radius:6px;background:var(--acc);color:#04111f;font:inherit;font-weight:600;cursor:pointer;margin:8px 8px 0 0}
button.act.red{background:var(--err);color:#fff}
button.act:disabled{opacity:.4}
.msg{margin-top:8px;min-height:1.2em}
.msg.err{color:var(--err)}.msg.ok{color:var(--ok)}
.big{font-size:2.6rem;font-weight:700;text-align:center;color:var(--dim)}
.big.on{color:var(--ok)}
</style>
</head>
<body>
<header><h1>Wheel</h1><span id="conn">sem ligação</span></header>
<nav>
<button data-tab="set" class="sel">Ajustes</button>
<button data-tab="cal">Calibração</button>
<button data-tab="dbg">Debugging</button>
</nav>
<main>

<section id="set" class="sel">
<div class="card">
<h2>Parâmetros</h2>
<form id="form" novalidate>
<label>Tempo de estabilidade (s) <small class="lim"></small><input type="number" id="stab" step="0.5"></label>
<label>Tempo máximo de rotação (s) <small class="lim"></small><input type="number" id="rot" step="0.5"></label>
<label class="chk"><input type="checkbox" id="slow"> Abrandar antes do fim de curso</label>
<label>Início do abrandamento (s) <small id="l_at"></small><input type="number" id="at" step="0.1"></label>
<button class="act" type="submit">Guardar</button>
<button class="act red" type="button" id="factory">Repor valores de fábrica</button>
<div class="msg" id="setMsg"></div>
</form>
</div>
</section>

<section id="cal">
<div class="card"><h2>HALL do objecto</h2><div class="big" id="c0">-</div></div>
<div class="card"><h2>HALL 0°</h2><div class="big" id="c1">-</div></div>
<div class="card"><h2>HALL 180°</h2><div class="big" id="c2">-</div></div>
<div class="card"><div class="msg" style="color:var(--dim)">ON = íman detetado. OFF = sem íman. O jogo continua ativo durante a calibração.</div></div>
</section>

<section id="dbg">
<div class="card"><h2>Estado do jogo</h2>
<div class="row"><span>Estado</span><span id="dState">-</span></div>
<div class="row"><span>Motor</span><span id="dMotor">-</span></div>
<div class="row"><span>Relé</span><span id="dRelay">-</span></div>
<div class="row"><span>Último erro</span><span id="dErr">-</span></div>
</div>
<div class="card"><h2>Cilindro</h2>
<button class="act" id="to0">Rodar para 0°</button>
<button class="act" id="to180">Rodar para 180°</button>
<div class="msg" id="rotMsg"></div>
</div>
<div class="card"><h2>Relé (fechadura)</h2>
<button class="act" id="relOn">Ativar relé</button>
<button class="act" id="relOff">Repor relé</button>
<div class="msg" id="relMsg"></div>
</div>
</section>

</main>
<script>
"use strict";
const $ = id => document.getElementById(id);
const STATES = ["À espera de retirar o objecto", "Armado", "A rodar para 180°", "Aberto", "A regressar para 0°", "A aguardar rearme", "Falha"];
const ERRORS = ["sem erro", "tempo máximo a rodar para 0°", "tempo máximo a rodar para 180°", "os dois fins de curso ativos", "STOP não confirmado pela HBridge"];
let tab = "set", formLoaded = false, busy = false;

function http(method, url, body) {
  const ctl = new AbortController();
  const timer = setTimeout(() => ctl.abort(), 2500);
  const opt = {method, signal: ctl.signal, cache: "no-store"};
  if (body !== undefined) opt.body = body;
  return fetch(url, opt).then(r => r.json().then(j => ({ok: r.ok, data: j}))).finally(() => clearTimeout(timer));
}
function setConn(on) { const c = $("conn"); c.className = on ? "on" : ""; c.textContent = on ? "ligado" : "sem ligação"; }
function fmtUp(ms) { const s = Math.floor(ms / 1000); return Math.floor(s / 3600) + " h " + Math.floor(s % 3600 / 60) + " min " + s % 60 + " s"; }
function say(id, ok, text) { const m = $(id); m.className = "msg " + (ok ? "ok" : "err"); m.textContent = text; }

// Sends a command and shows the answer next to the buttons
function send(url, body, msgId, okText, refill) {
  return http("POST", url, body).then(r => {
    const ok = r.ok && r.data.ok;
    say(msgId, ok, ok ? okText : (r.data.error || "Recusado."));
  }).catch(() => say(msgId, false, "Sem ligação ao dispositivo."))
    // Refill only after the answer, so that an older poll cannot show old values
    .then(() => { if (refill) formLoaded = false; return poll(); });
}

// ---- tabs
document.querySelectorAll("nav button").forEach(b => b.onclick = () => {
  tab = b.dataset.tab;
  document.querySelectorAll("nav button").forEach(x => x.classList.toggle("sel", x === b));
  document.querySelectorAll("section").forEach(s => s.classList.toggle("sel", s.id === tab));
  poll();
});

// ---- settings (the fields are only refilled on load and after an answer,
// so that typing is never overwritten by the polling)
$("form").onsubmit = e => {
  e.preventDefault();
  const stab = Math.round($("stab").valueAsNumber * 1000);
  const rot = Math.round($("rot").valueAsNumber * 1000);
  // A refused value keeps the previous one: the fields show it again
  const body = new URLSearchParams({stab: stab, rot: rot, slow: $("slow").checked ? 1 : 0, at: Math.round($("at").valueAsNumber * 1000)});
  send("/api/settings", body, "setMsg", "Guardado.", true);
};
$("factory").onclick = () => {
  if (!confirm("Repor os valores de fábrica? Os ajustes atuais serão perdidos.")) return;
  send("/api/factory", "", "setMsg", "Valores de fábrica repostos.", true);
};

// ---- debugging commands
$("to0").onclick = () => send("/api/rotate", new URLSearchParams({to: 0}), "rotMsg", "Pedido enviado.");
$("to180").onclick = () => send("/api/rotate", new URLSearchParams({to: 180}), "rotMsg", "Pedido enviado.");
$("relOn").onclick = () => send("/api/relay", new URLSearchParams({on: 1}), "relMsg", "Pedido enviado.");
$("relOff").onclick = () => send("/api/relay", new URLSearchParams({on: 0}), "relMsg", "Pedido enviado.");

// ---- live data
function render(d) {
  if (!formLoaded) {
    $("stab").value = (d.p.stab / 1000).toFixed(1);
    $("rot").value = (d.p.rot / 1000).toFixed(1);
    $("slow").checked = d.p.slow === 1;
    $("at").value = (d.p.at / 1000).toFixed(1);
    const pt = v => String(v).replace(".", ",");
    $("l_at").textContent = "(" + pt(d.lim.atMin / 1000) + " a " + pt(d.lim.atMax / 1000) + ", passos de " + pt(d.lim.atStep / 1000) + ")";
    document.querySelectorAll(".lim").forEach(x => {
      x.textContent = "(" + d.lim.min / 1000 + " a " + d.lim.max / 1000 + ", passos de " + String(d.lim.step / 1000).replace(".", ",") + ")";
    });
    formLoaded = true;
  }
  d.s.forEach((v, i) => {
    const el = $("c" + i);
    el.textContent = v ? "ON" : "OFF";
    el.className = "big" + (v ? " on" : "");
  });
  $("dState").textContent = STATES[d.state];
  $("dMotor").textContent = d.idle ? "parado" : "a rodar";
  $("dRelay").textContent = d.relay ? "ativo" : "repouso";
  $("dErr").textContent = d.err ? ERRORS[d.err] + ", há " + fmtUp(d.errAge) : ERRORS[0];

  // Same rules as the device, which checks them again
  const bothLimits = d.s[1] && d.s[2];
  $("to0").disabled = !d.idle || bothLimits || d.s[1] === 1;
  $("to180").disabled = !d.idle || bothLimits || d.s[2] === 1 || d.state === 6;
  $("relOn").disabled = !d.idle;
  $("relOff").disabled = !d.idle;
}
function poll() {
  if (document.hidden || busy) return;
  busy = true;
  return http("GET", "/api/state").then(r => { setConn(true); render(r.data); })
    .catch(() => setConn(false)).finally(() => { busy = false; });
}

poll();
setInterval(poll, 300);
</script>
</body>
</html>
)HTML";
