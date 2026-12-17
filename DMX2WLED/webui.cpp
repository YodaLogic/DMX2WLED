#include "webui.h"
#include "app.h"
#include "wled_sender.h"
#include <WebServer.h>
#include <WiFi.h>
#include <ArduinoJson.h>

namespace Web {

static WebServer server(80);

static const char INDEX_HTML[] PROGMEM = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>DMX to WLED</title>
<style>
:root{color-scheme:light dark;--b:#8884;--ok:#2a9d4a;--bad:#d33;--unk:#999}
body{font:15px system-ui,sans-serif;margin:0 auto;padding:12px;max-width:900px}
h1{font-size:20px;margin:6px 0} h2{font-size:15px;margin:0 0 8px}
.card{border:1px solid var(--b);border-radius:8px;padding:10px;margin:10px 0}
table{width:100%;border-collapse:collapse} td,th{padding:3px 4px;text-align:left;vertical-align:middle}
th{font-size:12px;opacity:.7;font-weight:600}
input[type=text],input[type=password],input[type=number]{padding:6px;box-sizing:border-box;max-width:100%}
input.w{width:100%} input.n{width:75px} input.h{width:150px}
button{padding:7px 12px;margin:2px;cursor:pointer}
.dot{display:inline-block;width:11px;height:11px;border-radius:50%;background:var(--unk)}
.s1{background:var(--ok)}.s2{background:var(--bad)}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:8px}
.grid label{display:flex;flex-direction:column;font-size:12px;gap:2px}
small,.mut{opacity:.65;font-size:12px}
.warn{color:var(--bad)} code{font-size:12px}
</style></head><body>
<h1>DMX &rarr; WLED bridge</h1>

<div class="card"><h2>Status</h2>
<div id="stat">loading...</div>
<div style="margin-top:6px">
<button onclick="cmd('out_toggle')">Toggle output (IO17)</button>
<button onclick="cmd('all_on')">All ON</button>
<button onclick="cmd('all_off')">All OFF</button>
</div></div>

<div class="card"><h2>WLED fixtures</h2>
<table><thead><tr><th></th><th>Name</th><th>IP / host</th><th>Start addr</th><th>Channels</th><th>Segments</th><th>Re-apply after preset</th><th>On</th><th></th></tr></thead>
<tbody id="rows"></tbody></table>
<button onclick="addFx()">+ Add fixture</button>
<div id="overlap" class="warn mut"></div>
<div class="mut">Each fixture uses 11 channels starting at its start address. Overlapping addresses are allowed (mirrored fixtures).</div>
</div>

<div class="card"><h2>Wi-Fi</h2>
<div class="grid">
<label>SSID<input type="text" id="ssid"></label>
<label>Password<input type="password" id="pass"></label>
<label>Device name (mDNS)<input type="text" id="hostname"></label>
</div></div>

<div class="card"><h2>Timing</h2>
<div class="grid">
<label>Settle window (ms)<input type="number" id="settleMs"></label>
<label>Min. interval per WLED (ms)<input type="number" id="minIntervalMs"></label>
<label>Fade time sent to WLED (ms)<input type="number" id="transitionMs"></label>
<label>Re-apply delay after preset (ms)<input type="number" id="presetReapplyMs"></label>
<label>HTTP timeout (ms)<input type="number" id="httpTimeoutMs"></label>
<label>Highest palette index<input type="number" id="maxPalette"></label>
</div>
<div class="mut" style="margin-top:6px">Re-apply (per fixture, table above): after a preset change the DMX values for ch 1, 3&ndash;11 are re-sent. Untick to let the preset's own look stay until the next DMX change.</div>
</div>

<button onclick="save()"><b>Save</b></button> <span id="msg"></span>

<div class="card"><h2>Channel map (per fixture)</h2>
<table><tr><td>1</td><td>Brightness</td><td>7&ndash;9</td><td>Background R / G / B</td></tr>
<tr><td>2</td><td>Preset: 0&ndash;9% = no change, 10%&ndash;19% = 1 ... 90%&ndash;99% = 9, 100% = no change</td><td>10</td><td>Effect speed</td></tr>
<tr><td>3</td><td>Palette (value = WLED palette index)</td><td>11</td><td>Effect intensity</td></tr>
<tr><td>4&ndash;6</td><td>Foreground R / G / B</td><td></td><td></td></tr></table></div>

<script>
const $=id=>document.getElementById(id);
let cfg=null;
const NUM=['settleMs','minIntervalMs','transitionMs','presetReapplyMs','httpTimeoutMs','maxPalette'];
async function load(){cfg=await (await fetch('/api/config')).json();render();}
function render(){
 $('ssid').value=cfg.ssid;$('pass').value='';$('pass').placeholder=cfg.passSet?'(unchanged)':'';
 $('hostname').value=cfg.hostname;NUM.forEach(k=>$(k).value=cfg[k]);
 rows();}
function rows(){
 const tb=$('rows');tb.innerHTML='';
 cfg.fixtures.forEach((f,i)=>{
  const tr=document.createElement('tr');
  tr.innerHTML=`<td><span class="dot" id="d${i}"></span></td>
  <td><input class="w" type="text" value="${esc(f.name)}" data-k="name"></td>
  <td><input class="h" type="text" value="${esc(f.host)}" data-k="host" placeholder="192.168.1.50"></td>
  <td><input class="n" type="number" min="1" max="502" value="${f.addr}" data-k="addr"></td>
  <td class="mut" id="r${i}"></td>
  <td><select data-k="segs">${[1,2,3,4].map(n=>`<option${n==f.segs?' selected':''}>${n}</option>`).join('')}</select></td>
  <td><input type="checkbox" ${f.re?'checked':''} data-k="re"></td>
  <td><input type="checkbox" ${f.en?'checked':''} data-k="en"></td>
  <td><button onclick="delFx(${i})">&times;</button></td>`;
  tr.querySelectorAll('input,select').forEach(inp=>inp.oninput=()=>{
   const k=inp.dataset.k;f[k]=inp.type=='checkbox'?inp.checked:((k=='addr'||k=='segs')?parseInt(inp.value)||1:inp.value);
   range(i);overlap();});
  tb.appendChild(tr);range(i);});
 overlap();}
function esc(s){return String(s).replace(/&/g,'&amp;').replace(/"/g,'&quot;').replace(/</g,'&lt;')}
function range(i){const a=cfg.fixtures[i].addr;$('r'+i).textContent=a+'\u2013'+(a+10)+(a>502?' !':'');}
function overlap(){const o=[];const f=cfg.fixtures;
 for(let i=0;i<f.length;i++)for(let j=i+1;j<f.length;j++)if(f[i].en&&f[j].en&&Math.abs(f[i].addr-f[j].addr)<11)o.push((i+1)+'&amp;'+(j+1));
 $('overlap').innerHTML=o.length?'Overlapping address ranges: fixtures '+o.join(', '):'';}
function addFx(){if(cfg.fixtures.length>=cfg.maxFixtures)return alert('Maximum reached');
 const l=cfg.fixtures[cfg.fixtures.length-1];const a=l?Math.min(l.addr+11,502):1;
 cfg.fixtures.push({name:'WLED '+(cfg.fixtures.length+1),host:'',addr:a,en:true,segs:1,re:true});rows();}
function delFx(i){cfg.fixtures.splice(i,1);rows();}
async function save(){
 const b={ssid:$('ssid').value,pass:$('pass').value,hostname:$('hostname').value,fixtures:cfg.fixtures};
 NUM.forEach(k=>b[k]=parseInt($(k).value)||0);
 const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});
 const j=await r.json();
 $('msg').textContent=j.ok?(j.reboot?'Saved - device is restarting (Wi-Fi changed)...':'Saved.'):('Error: '+j.error);
 if(j.ok&&!j.reboot)load();}
async function cmd(c){await fetch('/api/cmd?c='+c,{method:'POST'});poll();}
async function poll(){
 try{const s=await (await fetch('/api/status')).json();
  $('stat').innerHTML=`${s.ap?'Access-point mode':'Wi-Fi '+s.ip+' ('+s.rssi+' dBm)'} &middot; DMX: <b>${s.dmx?'OK '+s.fps+' fps':'no signal'}</b> &middot; Output: <b>${s.out?'enabled':'DISABLED'}</b> &middot; All-power override: <b>${s.allOff?'OFF':'none'}</b>`;
  s.fx.forEach((f,i)=>{const d=$('d'+i);if(d){d.className='dot s'+f.st;d.title='ok '+f.ok+' / err '+f.err+'  vals: '+f.v.join(' ');}});
 }catch(e){}}
load();poll();setInterval(poll,1500);
</script></body></html>)HTML";

static void sendJson(int code, const String& s) {
  server.send(code, "application/json", s);
}

static void handleStatus() {
  JsonDocument d;
  d["ap"] = app.apMode;
  d["ip"] = app.ip;
  d["rssi"] = WiFi.RSSI();
  d["dmx"] = appDmxActive();
  d["fps"] = app.fps;
  d["out"] = Sender::outputEnabled();
  d["allOff"] = Sender::allOff();
  JsonArray a = d["fx"].to<JsonArray>();
  for (uint8_t i = 0; i < Sender::count(); i++) {
    Sender::FxStatus st;
    Sender::getStatus(i, st);
    JsonObject o = a.add<JsonObject>();
    o["st"] = st.state;
    o["ok"] = st.okCount;
    o["err"] = st.errCount;
    JsonArray v = o["v"].to<JsonArray>();
    for (uint8_t c = 0; c < CH_PER_FIXTURE; c++) v.add(st.vals[c]);
  }
  String out;
  serializeJson(d, out);
  sendJson(200, out);
}

static void handleGetConfig() {
  sendJson(200, settingsToJson(gS));
}

static void handlePostConfig() {
  String err;
  Settings t = gS;
  if (!settingsFromJson(t, server.arg("plain").c_str(), err)) {
    JsonDocument d;
    d["ok"] = false;
    d["error"] = err;
    String o;
    serializeJson(d, o);
    sendJson(400, o);
    return;
  }
  bool wifiChanged = strcmp(t.ssid, gS.ssid) || strcmp(t.pass, gS.pass) || strcmp(t.hostname, gS.hostname);
  gS = t;
  settingsSave(gS);
  appConfigChanged(wifiChanged);
  sendJson(200, String("{\"ok\":true,\"reboot\":") + (wifiChanged ? "true" : "false") + "}");
}

static void handleCmd() {
  String c = server.arg("c");
  if (c == "out_toggle") appSetOutput(!Sender::outputEnabled());
  else if (c == "all_on") appAllPower(true);
  else if (c == "all_off") appAllPower(false);
  else {
    sendJson(400, "{\"ok\":false}");
    return;
  }
  sendJson(200, "{\"ok\":true}");
}

void begin() {
  server.on("/", HTTP_GET, []() {
    server.send_P(200, "text/html", INDEX_HTML);
  });
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/config", HTTP_GET, handleGetConfig);
  server.on("/api/config", HTTP_POST, handlePostConfig);
  server.on("/api/cmd", HTTP_POST, handleCmd);
  server.onNotFound([]() {
    server.send(404, "text/plain", "Not found");
  });
  server.begin();
}

void handle() {
  server.handleClient();
}

}  // namespace Web
