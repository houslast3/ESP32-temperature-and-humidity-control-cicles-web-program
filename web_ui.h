#pragma once
#include <Arduino.h>

// UI Dark minimalista embutida
static const char INDEX_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="pt-br">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>Salina Simulada</title>
<style>
:root{--bg:#0f1115;--panel:#161a22;--muted:#8b93a7;--fg:#e6edf3;--acc:#7aa2f7;--ok:#34d399;--warn:#f59e0b;--err:#ef4444}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:14px system-ui,Segoe UI,Roboto}
.container{max-width:1100px;margin:0 auto;padding:16px}
.card{background:var(--panel);border:1px solid #1f2633;border-radius:12px;padding:16px;margin:12px 0}
h1{font-size:20px;margin:0 0 8px}
label{display:block;margin:8px 0 4px;color:var(--muted)}
input,button,select,textarea{background:#0b0e14;color:var(--fg);border:1px solid #243046;border-radius:8px;padding:8px}
button{cursor:pointer}
.row{display:flex;gap:12px;flex-wrap:wrap}
.col{flex:1;min-width:240px}
.badge{padding:3px 8px;border-radius:999px;font-size:12px;border:1px solid #2a3448}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px}
#log{height:130px;overflow:auto;background:#0b0e14;padding:8px;border-radius:8px;border:1px solid #243046}
canvas{width:100%;height:160px;background:#0b0e14;border:1px solid #243046;border-radius:8px}
.small{font-size:12px;color:var(--muted)}
.state-on{color:var(--ok)}.state-off{color:#ef4444}
</style>
</head>
<body>
<div class="container">
  <h1>Salina Simulada Acelerada</h1>
  <div class="grid">
    <div class="card">
      <div class="row">
        <div class="col"><div>WiFi: <span id="wifi" class="badge">...</span></div></div>
        <div class="col"><div>IP: <span id="ip" class="badge">-</span></div></div>
        <div class="col"><div>Status: <span id="status" class="badge">Parado</span></div></div>
        <div class="col"><div>Passo: <span id="step" class="badge">-</span></div></div>
        <div class="col"><div>Tempo restante: <span id="remain" class="badge">-</span></div></div>
      </div>
      <div class="row" style="margin-top:8px">
        <button id="btnStart">Iniciar</button>
        <button id="btnStop">Parar</button>
        <a href="/wifi" style="margin-left:auto;text-decoration:none" class="badge">Configurar WiFi</a>
      </div>
    </div>

    <div class="card">
      <h3>Sensores</h3>
      <div class="grid">
        <div>Temp: <b id="t">-</b> °C</div>
        <div>Umidade: <b id="h">-</b> %</div>
        <div>Pressão: <b id="p">-</b> hPa</div>
      </div>
      <div class="grid" style="margin-top:8px">
        <div>Lâmpada: <span id="r" class="badge">-</span></div>
        <div>Umidificador: <span id="u" class="badge">-</span></div>
        <div>Exaustor: <span id="fx" class="badge">-</span></div>
        <div>Pressurizador: <span id="fp" class="badge">-</span></div>
      </div>
      <div style="margin-top:8px" class="grid">
        <div>
          <div class="small">Temperatura</div>
          <canvas id="chartT"></canvas>
        </div>
        <div>
          <div class="small">Umidade</div>
          <canvas id="chartH"></canvas>
        </div>
        <div>
          <div class="small">Pressão</div>
          <canvas id="chartP"></canvas>
        </div>
      </div>
    </div>

    <div class="card">
      <h3>Umidificador</h3>
      <div class="grid">
        <div><label>Intervalo do pulso (min)</label><input id="pulseEveryMin" type="number" step="1"></div>
        <div><label>Duração do pulso (s)</label><input id="pulseDurSec" type="number" step="0.1"></div>
        <div><label>Umidade alvo (%)</label><input id="globalHumTarget" type="number" step="0.1"></div>
        <div><label>Histerese (±%)</label><input id="globalHumHyst" type="number" step="0.1"></div>
      </div>
      <div class="row" style="margin-top:8px">
        <button id="saveSettings">Salvar</button>
      </div>
    </div>

    <div class="card">
      <h3>Programação</h3>
      <div class="small">Monte sequência de passos. Deixe em branco alvos que não deseja controlar nesse passo.</div>
      <div id="steps"></div>
      <div style="margin-top:8px" class="row">
        <button id="add">Adicionar passo</button>
        <label><input type="checkbox" id="repeat" checked> Repetir</label>
        <button id="send">Enviar & Iniciar</button>
      </div>
      <div id="log" class="small"></div>
    </div>
  </div>
</div>
<script>
const $=s=>document.querySelector(s);
const stepsDiv=$('#steps');
const logBox=$('#log');
const chartCtx=$('#chart');
let labels=[], tdata=[], hdata=[], pdata=[];

function log(m){ logBox.textContent += m+'\n'; logBox.scrollTop=logBox.scrollHeight; }
function addStepRow(v={}){
  const d=document.createElement('div'); d.className='step row';
  d.innerHTML=`
  <div class="col"><label>Temp (°C)</label><input type="number" step="0.1" value="${v.tempC??''}"></div>
  <div class="col"><label>Histerese Temp (±°C)</label><input type="number" step="0.1" value="${v.tempHystC??''}"></div>
  <div class="col"><label>Umid (%)</label><input type="number" step="0.1" value="${v.humPct??''}"></div>
  <div class="col"><label>Histerese Umid (±%)</label><input type="number" step="0.1" value="${v.humHystPct??''}"></div>
  <div class="col"><label>Umid. Máx p/ Exaustor (%)</label><input type="number" step="0.1" value="${v.humExMax??''}"></div>
  <div class="col"><label>Press (hPa)</label><input type="number" step="0.1" value="${v.pres_hPa??''}"></div>
  <div class="col"><label>Duração</label>
    <div class="row"><input type="number" placeholder="min" style="width:80px"> 
    <span style="align-self:center">min</span>
    <input type="number" placeholder="seg" style="width:80px"> 
    <span style="align-self:center">s</span></div>
  </div>
  <div class="col" style="max-width:120px;align-self:end"><button class="del">Remover</button></div>`;
  d.querySelector('.del').onclick=()=>d.remove();
  stepsDiv.appendChild(d);
}
$('#add').onclick=()=>addStepRow();

async function fetchJSON(u){ const r=await fetch(u); return r.json(); }
async function post(u,b){ const r=await fetch(u,{method:'POST',headers:{'Content-Type':'text/plain'},body:JSON.stringify(b)}); return r.text(); }

async function refresh(){
  try{
    const m=await fetchJSON('/metrics');
    $('#wifi').textContent = m.connected? 'Conectado':'Desconectado';
    $('#ip').textContent = m.ip || '-';
    $('#status').textContent = m.running? 'Rodando':'Parado';
    $('#step').textContent = (m.stepIdx+1)+' / '+m.stepCount;
    $('#remain').textContent = m.stepRemain_s+'s';
    $('#t').textContent = (m.temp??0).toFixed(1);
    $('#h').textContent = (m.hum??0).toFixed(1);
    $('#p').textContent = (m.pres??0).toFixed(1);
    // estados com cores
    const setState=(el,on)=>{el.textContent=on?'ON':'OFF'; el.classList.remove('state-on','state-off'); el.classList.add(on?'state-on':'state-off');}
    setState($('#r'), m.relay);
    setState($('#u'), m.humid);
    setState($('#fx'), m.fan_ex);
    setState($('#fp'), m.fan_pr);

    const ts=new Date().toLocaleTimeString();
    labels.push(ts); tdata.push(m.temp); hdata.push(m.hum); pdata.push(m.pres);
    if(labels.length>120){ labels.shift(); tdata.shift(); hdata.shift(); pdata.shift(); }
    drawChart(chartT, tdata, '#f87171');
    drawChart(chartH, hdata, '#34d399');
    drawChart(chartP, pdata, '#60a5fa');
  }catch(e){ /* ignore */ }
}
setInterval(refresh, 1000);

async function loadSettings(){
  try{
    const s=await fetchJSON('/settings');
    if(s.pulseEveryMin!=null) $('#pulseEveryMin').value = s.pulseEveryMin;
    if(s.pulseDurMs!=null) $('#pulseDurSec').value = (s.pulseDurMs/1000).toFixed(2);
    if(s.globalHumTarget!=null && !Number.isNaN(s.globalHumTarget)) $('#globalHumTarget').value = s.globalHumTarget;
    if(s.globalHumHyst!=null && !Number.isNaN(s.globalHumHyst)) $('#globalHumHyst').value = s.globalHumHyst;
  }catch(e){}
}

document.getElementById('saveSettings').onclick=async()=>{
  const b={
    pulseEveryMin: parseInt($('#pulseEveryMin').value||'10'),
    pulseDurMs: Math.round(parseFloat($('#pulseDurSec').value||'0.5')*1000),
    globalHumTarget: $('#globalHumTarget').value? parseFloat($('#globalHumTarget').value) : null,
    globalHumHyst: $('#globalHumHyst').value? parseFloat($('#globalHumHyst').value) : null,
  };
  try{ await post('/settings', b); log('Configurações salvas'); }catch(e){ log('Erro: '+e); }
};

$('#send').onclick=async()=>{
  const steps=[];
  stepsDiv.querySelectorAll(':scope > .step').forEach(row=>{
    const inputs = row.querySelectorAll('input');
    const temp = inputs[0], tempH = inputs[1], hum = inputs[2], humH = inputs[3], humEx = inputs[4], pres = inputs[5], min = inputs[6], sec = inputs[7];
    const dur_s = (parseInt(min.value||0)*60) + parseInt(sec.value||0);
    const s={dur_s};
    if (temp.value!=='') s.tempC=parseFloat(temp.value);
    if (tempH.value!=='') s.tempHystC=parseFloat(tempH.value);
    if (hum.value!=='') s.humPct=parseFloat(hum.value);
    if (humH.value!=='') s.humHystPct=parseFloat(humH.value);
    if (humEx.value!=='') s.humExMax=parseFloat(humEx.value);
    if (pres.value!=='') s.pres_hPa=parseFloat(pres.value);
    if (dur_s>0) steps.push(s);
  });
  if (!steps.length) return log('Nenhum passo válido.');
  const body={repeat:$('#repeat').checked, steps};
  try{ const res=await post('/program', body); log(res); }catch(e){ log('Erro: '+e); }
};
$('#btnStart').onclick=()=>fetch('/start',{method:'POST'});
$('#btnStop').onclick=()=>fetch('/stop',{method:'POST'});

// Gráfico leve em canvas
function drawChart(canvas, series, color){
  const ctx=canvas.getContext('2d');
  const w=canvas.clientWidth, h=canvas.clientHeight; canvas.width=w; canvas.height=h;
  ctx.fillStyle='#0b0e14'; ctx.fillRect(0,0,w,h); ctx.strokeStyle='#243046';
  for(let i=0;i<6;i++){ const y=i*h/6; ctx.beginPath(); ctx.moveTo(0,y); ctx.lineTo(w,y); ctx.stroke(); }
  const n=labels.length; if(!n) return;
  const vals=series.filter(x=>isFinite(x)); if(!vals.length) return;
  const mn=Math.min(...vals), mx=Math.max(...vals);
  function yFor(v){ if(!isFinite(v)||mx==mn) return h/2; return h - ( (v-mn)/(mx-mn) )*h; }
  ctx.beginPath(); ctx.strokeStyle=color; ctx.lineWidth=2;
  for(let i=0;i<n;i++){ const x=i*w/Math.max(1,n-1); const y=yFor(series[i]); if(i==0) ctx.moveTo(x,y); else ctx.lineTo(x,y); }
  ctx.stroke();
}

// Carrega programa atual e monta UI
(async()=>{
  try{ const p=await fetchJSON('/program'); if(p.steps){ p.steps.forEach(addStepRow); $('#repeat').checked = p.repeat??true; } }catch(e){}
  await loadSettings();
})();
</script>
</body></html>
)HTML";

static const char WIFI_HTML[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Configurar WiFi</title>
<style>body{font-family:system-ui;margin:0;background:#0f1115;color:#e6edf3} .wrap{max-width:760px;margin:40px auto;padding:0 16px} .card{background:#161a22;border:1px solid #1f2633;border-radius:12px;padding:16px;margin:16px 0}input,button{padding:10px;margin:6px 0;background:#0b0e14;color:#e6edf3;border:1px solid #243046;border-radius:8px}button{cursor:pointer}</style>
</head><body><div class="wrap">
<div class="card">
  <h2>Adicionar rede manual</h2>
  <form id="addForm">
    <input name="ssid" placeholder="SSID" required style="width:100%">
    <input name="pass" placeholder="Senha" type="password" required style="width:100%">
    <button type="submit">Salvar</button>
  </form>
  <div class="small" style="color:#8b93a7">O dispositivo tentará conectar à rede salva quando disponível. Se nenhuma rede salva estiver disponível no boot, ele entra em modo AP e permanece até reiniciar.</div>
</div>

<div class="card">
  <h2>Redes disponíveis</h2>
  <button id="scanBtn">Atualizar lista</button>
  <div id="scanList"></div>
</div>

<div class="card">
  <h2>Redes salvas</h2>
  <div id="savedList"></div>
</div>

<script>
async function fetchJSON(u){ const r=await fetch(u); return r.json(); }
async function postForm(u, obj){ const body=new URLSearchParams(obj); const r=await fetch(u,{method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'}, body}); return r.text(); }

async function loadSaved(){ try{ const arr=await fetchJSON('/wifi/saved'); const box=document.getElementById('savedList'); box.innerHTML=''; if(!arr.length){ box.textContent='Nenhuma rede salva.'; return; } arr.forEach(it=>{ const d=document.createElement('div'); d.style.display='flex'; d.style.justifyContent='space-between'; d.style.alignItems='center'; d.style.gap='8px'; d.innerHTML=`<div><b>${it.ssid}</b></div>`; const del=document.createElement('button'); del.textContent='Remover'; del.onclick=async()=>{ await postForm('/wifi/delete',{ssid:it.ssid}); await loadSaved(); }; d.appendChild(del); box.appendChild(d); }); }catch(e){ console.log(e); } }

async function loadScan(){ try{ const arr=await fetchJSON('/wifi/scan'); const box=document.getElementById('scanList'); box.innerHTML=''; if(!arr.length){ box.textContent='Nenhuma rede encontrada.'; return; } arr.sort((a,b)=>b.rssi-a.rssi); arr.forEach(it=>{ const row=document.createElement('div'); row.style.display='grid'; row.style.gridTemplateColumns='1fr auto auto'; row.style.gap='8px'; row.style.alignItems='center'; const info=document.createElement('div'); info.innerHTML=`<b>${it.ssid}</b> <span style="color:#8b93a7">RSSI ${it.rssi}</span>`; const pass=document.createElement('input'); pass.type='password'; pass.placeholder='Senha'; const add=document.createElement('button'); add.textContent='Salvar'; add.onclick=async()=>{ const pwd=pass.value||''; await postForm('/wifi/add',{ssid:it.ssid, pass:pwd}); await loadSaved(); }; row.appendChild(info); row.appendChild(pass); row.appendChild(add); box.appendChild(row); }); }catch(e){ console.log(e); } }

document.getElementById('scanBtn').onclick=loadScan;
document.getElementById('addForm').onsubmit=async(ev)=>{ ev.preventDefault(); const f=ev.target; const ssid=f.ssid.value.trim(); const pass=f.pass.value; if(!ssid) return; await postForm('/wifi/add',{ssid, pass}); f.reset(); await loadSaved(); };

// init
loadSaved(); loadScan();
</script>
</div></body></html>
)HTML";
