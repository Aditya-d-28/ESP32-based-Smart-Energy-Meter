#pragma once
#include <pgmspace.h>

// =============================================================================
//  The web dashboard: one self-contained page, no external scripts or fonts,
//  because a phone on the meter's own hotspot has no internet to fetch them
//  from. It polls /api every 2 s. Unknown values (null) show as "---", the
//  same way the TFT shows them.
// =============================================================================

static const char DASHBOARD_HTML[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smart Energy Meter</title>
<style>
:root{--bg:#0b0d10;--card:#161a20;--text:#e8eaed;--muted:#8a94a3;--line:#2a313b;--prime:#22d3ee}
@media (prefers-color-scheme:light){:root{--bg:#f4f5f7;--card:#fff;--text:#111418;--muted:#5b6472;--line:#e3e6ea;--prime:#0e7490}}
*{box-sizing:border-box}
body{margin:0;padding:16px;background:var(--bg);color:var(--text);font:16px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
h1{font-size:18px;margin:0 0 14px}
h2{font-size:12px;margin:0 0 8px;color:var(--muted);text-transform:uppercase;letter-spacing:.07em}
.grid{display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));max-width:1100px}
.card{background:var(--card);border-radius:12px;padding:16px}
.hero{font-size:40px;font-weight:650;color:var(--prime);font-variant-numeric:tabular-nums;line-height:1.1}
.hero small{font-size:16px;color:var(--muted);font-weight:400}
.row{display:flex;justify-content:space-between;gap:12px;padding:4px 0}
.row span:first-child{color:var(--muted)}
.row span:last-child{font-variant-numeric:tabular-nums;text-align:right}
.total{border-top:1px solid var(--line);margin-top:6px;padding-top:8px;font-weight:650}
.total span:last-child{color:var(--prime)}
#banner{display:none;max-width:1100px;margin:0 0 12px;padding:10px 14px;border-radius:10px;background:var(--text);color:var(--bg);font-weight:650}
#foot{color:var(--muted);font-size:13px;margin-top:14px}
</style></head><body>
<h1>Smart Energy Meter</h1>
<div id="banner">PZEM comms failed. Live values are unknown until the link recovers.</div>
<div class="grid">
 <section class="card"><h2>Energy - our meter</h2>
  <div class="hero"><span id="ours">---</span> <small>kWh</small></div>
  <div class="row"><span>PZEM counter</span><span id="pzem">---</span></div>
  <div class="row"><span>This session</span><span id="sess">---</span></div>
 </section>
 <section class="card"><h2>Live</h2>
  <div class="row"><span>Voltage</span><span id="v">---</span></div>
  <div class="row"><span>Current</span><span id="i">---</span></div>
  <div class="row"><span>Power</span><span id="p">---</span></div>
  <div class="row"><span>Power factor</span><span id="pf">---</span></div>
  <div class="row"><span>Frequency</span><span id="f">---</span></div>
 </section>
 <section class="card"><h2>Current bill - running</h2>
  <div class="row"><span>Units</span><span id="b_kwh">---</span></div>
  <div class="row"><span>Energy charge</span><span id="b_energy">---</span></div>
  <div class="row"><span>Fixed charge</span><span id="b_fixed">---</span></div>
  <div class="row"><span>Surcharges</span><span id="b_surcharge">---</span></div>
  <div class="row"><span>Tax</span><span id="b_tax">---</span></div>
  <div class="row total"><span>Total</span><span id="b_total">---</span></div>
 </section>
 <section class="card"><h2>Last bill</h2>
  <div class="row"><span>Closed</span><span id="l_date">---</span></div>
  <div class="row"><span>Units</span><span id="l_kwh">---</span></div>
  <div class="row total"><span>Total</span><span id="l_total">---</span></div>
  <p><canvas id="qr" hidden></canvas></p><a id="pay" hidden>Pay with a UPI app</a>
 </section>
</div>
<div id="foot">Connecting...</div>
<script>
const $=id=>document.getElementById(id);
const num=(x,d,u)=>x==null?'---':x.toFixed(d)+(u?' '+u:'');
const rs=x=>x==null?'---':'₹ '+x.toFixed(2);
const day=s=>s==null?'date unknown':new Date(s*1000).toLocaleDateString('en-IN',{timeZone:'Asia/Kolkata'});
function bill(pre,b){
 $(pre+'kwh').textContent=num(b.kwh,3,'kWh');
 ['energy','fixed','surcharge','tax','total'].forEach(k=>{const e=$(pre+k);if(e)e.textContent=rs(b[k]);});
}
let qk;
async function pay(u){
 if(u===qk)return;
 const c=$('qr'),a=$('pay');c.hidden=a.hidden=!u;
 if(u){a.href=u;const r=(await(await fetch('/qr')).text()).trim().split('\n'),s=5,x=c.getContext('2d');
  c.width=c.height=(r.length+8)*s;x.fillStyle='#fff';x.fillRect(0,0,c.width,c.width);x.fillStyle='#000';
  r.forEach((l,y)=>[...l].forEach((b,i)=>b>'0'&&x.fillRect((i+4)*s,(y+4)*s,s,s)));}
 qk=u;
}
async function tick(){
 try{
  const j=await (await fetch('/api',{cache:'no-store'})).json();
  $('banner').style.display=j.comms?'none':'block';
  $('ours').textContent=num(j.kwh.ours,4);
  $('pzem').textContent=num(j.kwh.pzem,3,'kWh');
  $('sess').textContent=num(j.kwh.session,4,'kWh');
  $('v').textContent=num(j.v,1,'V');
  $('i').textContent=num(j.i,3,'A');
  $('p').textContent=num(j.p,1,'W');
  $('pf').textContent=num(j.pf,2);
  $('f').textContent=num(j.f,2,'Hz');
  bill('b_',j.bill);
  if(j.last_bill){bill('l_',j.last_bill);$('l_date').textContent=day(j.last_bill.epoch);}
  else{$('l_date').textContent='none closed yet';}
  await pay(j.last_bill&&j.last_bill.upi);
  const up=j.uptime_s,h=Math.floor(up/3600),m=Math.floor(up/60)%60;
  $('foot').textContent='Updated '+new Date().toLocaleTimeString()+' · meter up '+h+'h '+m+'m'+(j.clock?'':' · meter clock not set');
 }catch(e){$('foot').textContent='Meter unreachable - retrying';}
}
tick();setInterval(tick,2000);
</script></body></html>)HTML";
