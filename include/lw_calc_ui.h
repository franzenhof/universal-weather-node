#pragma once
// The LoRaWAN payload calculator of the settings page (step 5, docs/design/inputs-values-outputs.md "UI"). Data from the page: LWF (per
// payload bit [size in bytes, drop group or -1], from BIN_FIELDS), LWG (the drop groups' names, in drop order), LWNOW (the bits the node
// would send now), LWDR (the region's uplink data rates [DR, SF, bandwidth kHz, largest payload] from RadioLib's band table), LWDC (the
// region's duty cycle in ms of airtime per hour, RadioLib's band dutyCycle: 36000 = 1 %, 0 = none, e.g. US915) and the
// texts in LWT. Rows: tr[data-bit] (a slot: its select 'fixed' = the standard content, '' = off, a value = present), tr[data-lwc] (a custom
// field: select, 4-byte box lww<n>). It follows the form live and shows the payload size, per data rate the airtime (Semtech formula, 13
// bytes of LoRaWAN overhead, CR 4/5, 8 preamble symbols, CRC, low-data-rate optimisation above 16 ms a symbol), what is left out at the
// data rate (the node's own drop order), the shortest interval for the region's duty cycle and TTN's 30 s a day (the column of the network
// chosen in lwnet highlighted, a cell red when the interval breaks its limit) and the airtime a day at the interval; the row of the data
// rate of the last uplink (LWCUR, -1 = none yet) is marked and summed up above the table. The node itself stretches a too short
// interval (src/lw_interval.h, same limits). Worst case: a configured value counts as present; MAC answers (FOpts) can take a few
// bytes. Also the remove button of a custom field row. The functions between the PURE markers need no DOM (test/lw_calc_ui.test.js,
// against the host encoder).
static const char LW_CALC_JS[] = R"JS(
// PURE-BEGIN
function lwSize(F,pres,cust){var n=1,hi=0,i;for(i=0;i<F.length;i++)if(pres[i]){n+=F[i][0];hi=i;}n+=Math.floor(hi/7)+1;if(cust.length)n+=1+cust.reduce(function(a,b){return a+b;},0);return n;}
function lwToa(len,sf,bw){var t=Math.pow(2,sf)/bw,de=t>16?1:0,n=8+Math.max(Math.ceil((8*(len+13)-4*sf+44)/(4*(sf-2*de)))*5,0);return(12.25+n)*t;}
function lwPlan(F,G,pres,cust,limit){pres=pres.slice();cust=cust.slice();var out=[],i,g;
function sz(){return lwSize(F,pres,cust.filter(function(c){return c>0;}));}
function drop(k){var a=false;F.forEach(function(f,j){if(f[1]===k&&pres[j]){pres[j]=false;a=true;}});return a;}
while(sz()>limit){if(drop(0)){out.push(G[0]);continue;}
for(i=7;i>=0&&!cust[i];i--);if(i>=0){cust[i]=0;out.push('custom '+(i+1));continue;}
for(g=1;g<G.length;g++)if(drop(g)){out.push(G[g]);break;}
if(g>=G.length)break;}
return{size:sz(),dropped:out};}
function lwLim(a,sec,dc){var duty=dc>0?a*3600000/dc:0,ttn=Math.max(a*2880,duty);return{duty:duty,ttn:ttn,day:sec>0?a*86400/sec:0,bd:sec>0&&sec*1000<duty,bt:sec>0&&sec*1000<ttn};}
function lwF(t,a){return String(t).replace(/\{(\d)\}/g,function(m,i){return a[+i];});}
// PURE-END
function lwNum(x){return x<1000?Math.round(x)+' ms':x<60000?(x/1000).toFixed(1)+' s':Math.round(x/1000)+' s';}
function lwCalc(){var box=document.getElementById('lwcalc');if(!box||!window.LWF)return;var T=window.LWT,F=LWF,pres=F.map(function(f,i){return LWNOW.indexOf(i)>=0;}),cust=[0,0,0,0,0,0,0,0];
document.querySelectorAll('tr[data-bit]').forEach(function(r){var s=r.querySelector('select'),v=s?s.value:'fixed';if(v!=='fixed')pres[+r.getAttribute('data-bit')]=v!=='';});
document.querySelectorAll('tr[data-lwc]').forEach(function(r){var s=r.querySelector('select'),b=r.querySelector('input[type=checkbox]');if(s&&s.value)cust[+r.getAttribute('data-lwc')-1]=b&&b.checked?5:3;});
var used=cust.filter(function(c){return c>0;}),size=lwSize(F,pres,used),iv=document.querySelector('input[name=uplinksec]'),sec=iv?+iv.value:0,ns=document.querySelector('select[name=lwnet]'),own=!!ns&&ns.value==='1',rows='',sum='';
var HI='background:rgba(52,152,219,.14);',RED='color:#c0392b;';
function td(t,hi,bad){var st=(hi?HI:'')+(bad?RED:'');return'<td'+(st?' style="'+st+'"':'')+'>'+t+'</td>';}
function th(t,hi){return'<th'+(hi?' style="'+HI+'"':'')+'>'+t+'</th>';}
var h='<table class="rft"><tr><th>SF</th><th>'+T.mx+'</th><th>'+T.at+'</th>'+th(T.dc,own)+th(T.tn,!own)+th(T.pd,0)+'<th></th></tr>';
LWDR.forEach(function(d){var p=lwPlan(F,LWG,pres,cust,d[3]),a=lwToa(p.size,d[1],d[2]),L=lwLim(a,sec,LWDC),cur=d[0]===LWCUR,lim=own?LWDC*24:30000,bad=own?L.bd:L.bt;
var day=sec>0?(lim>0?lwF(T.of,[lwNum(L.day),lwNum(lim)]):lwNum(L.day)):'',dut=LWDC>0?lwNum(L.duty):T.nd;
if(cur)sum=' &middot; '+lwF(bad?T.nf:T.fi,['DR'+d[0]+' (SF'+d[1]+')',day,own?dut:lwNum(L.ttn)]);
rows+='<tr'+(cur?' style="font-weight:bold"':'')+'><td style="white-space:nowrap">SF'+d[1]+' / '+d[2]+(cur?' &#9664; '+T.cu:'')+'</td><td>'+d[3]+'</td><td style="white-space:nowrap">'+lwNum(a)+(p.size!==size?' ('+p.size+' '+T.b+')':'')+'</td>'+td(dut,own,L.bd)+td(lwNum(L.ttn),!own,L.bt)+td(day,0,sec>0&&lim>0&&L.day>lim)+'<td>'+(p.dropped.length?valsEsc(T.dr+': '+p.dropped.join(', ')):'')+'</td></tr>';});
if(LWCUR<0)sum=' &middot; '+T.nu;
box.innerHTML='<p><b>'+lwF(T.s1,[size,sec>0?Math.floor(86400/sec):0,sec])+'</b>'+sum+'</p>'+h+rows+'</table>'+(used.length&&LWDR.some(function(d){return d[1]===12&&size>d[3];})?'<p style="color:#c0392b">'+valsEsc(T.w)+'</p>':'')+'<p class="dim">'+valsEsc(T.n)+'</p>';}
document.addEventListener('DOMContentLoaded',function(){var d=document,c=d.getElementById('lwcopy');if(c)c.addEventListener('click',function(){fetch('/decoder?names=1').then(function(r){return r.text();}).then(function(t){if(navigator.clipboard&&navigator.clipboard.writeText)navigator.clipboard.writeText(t);else{var a=d.createElement('textarea');a.value=t;d.body.appendChild(a);a.select();d.execCommand('copy');d.body.removeChild(a);}c.textContent=c.textContent+' ✓';});});
var f=d.getElementById('lwbox');if(f){f.addEventListener('change',lwCalc);f.addEventListener('input',lwCalc);
f.addEventListener('click',function(e){var b=e.target.closest&&e.target.closest('button[data-lwrm]');if(!b)return;var r=b.closest('tr'),s=r.querySelector('select'),k=r.querySelector('input[type=checkbox]');
if(k)k.checked=false;if(s){s.value='';s.dispatchEvent(new Event('change',{bubbles:true}));}if(r.cells[3])r.cells[3].innerHTML='';r.className='fr';r.setAttribute('data-g','lwc');var ab=d.querySelector('button.addbtn[data-add=lwc]');if(ab)ab.classList.remove('nomore');});}
['uplinksec','lwnet'].forEach(function(n){var u=d.querySelector('[name='+n+']');if(u){u.addEventListener('input',lwCalc);u.addEventListener('change',lwCalc);}});lwCalc();});
)JS";
