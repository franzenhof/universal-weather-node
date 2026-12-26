#pragma once
// The value list of the settings page (Values tab; step 4c-2, K26) is built in the browser from the page's VALS / SENS data
// (settings_vals.h) instead of being repeated in HTML, as a tree: the station (its values in the sub-groups TV_SG, open) and every sensor
// (custom ID, name, source kind, value count; closed) are nodes, every value a row with its current number, the outputs that send it
// (read-only badges), the quantity select (by key), the history tick, aggregation, band, chart button and cost. Every row is in the form
// whether its node is open or not (a closed node only hides it), so the field names and what is posted are as before:
// vq_<id>, vh_<id>, va_<id>, vb_<id> with <id> = "<internal ID>_<key>" (the station: "station_<key>"). The search field hides what
// does not match. The tree itself (tvHtml, tvWire: nested <ul> / <li>, CSS-drawn lines in PAGE_CSS, a boxed +/- expander on the line)
// is shared with the output selection trees (out_tree.h). The functions between the PURE markers need no DOM (test/vals_table.test.js).
// In the script: the shared tree is a node {k, h: its header HTML, c: children, open} or a leaf {h, q: its search text}; a closed node's <ul> is
// hidden and the last child of a level is .tvl. Also: the station's values in sub-groups (groups of value indices), a network value's kind and
// input unit (a small select each, the unit only where the quantity has more than one), the correction (value x factor + offset, v[11] =
// "factor|offset", shown open while one is set; a station row has none: its base rows link to the sensor value they take, where the
// correction is set (v[11] = "@iid.key" with flag 262144, valsSrc; a click opens that sensor's node and scrolls to the row); plain text fields, no inputmode: a numeric keypad (Samsung) has no minus for a negative
// offset, Dirk27 2026-12-14; the save takes a comma too), aggregation and band as a second line while the tick is set.
// The last two cells (Sliding, Memory) are filled by valsExtra (views_ui.h) for the rows that offer views; the Records cell before them by recCol (rec_ui.h).
// The chart button (Create chart) is in every recordable row at its place: active while the value is recorded, shown greyed with a hint
// while a changed tick is not saved yet (data-rec = recorded now); the last changed row is noted in data-last for form_ui.h vhBack.
// Station sub-groups: TV_SG by key; a station value missing there goes by its base key (qnh.trend1h -> qnh), else by its quantity
// (TV_SGQ), so none stays without a sub-group (tvSgOf, also used by out_tree.h).
static const char VALS_TABLE_JS[] = R"JS(
// PURE-BEGIN
function valsId(ref){return ref.replace(/^@/,'').replace('.','_');}
function valsEsc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/"/g,'&quot;');}
var TV_SG={temp:'th',hum:'th',dew:'th',feels:'th',vpd:'th',cloudbase:'th','temp.trend1h':'th',
wind:'wind',gust:'wind',dir:'wind','wind.avg10m':'wind','wind.gust10m':'wind','dir.avg10m':'wind',bft:'wind',dir_text:'wind',wind_run:'wind','wind_run.today':'wind',
rain:'rain','rain.delta':'rain','rain.today':'rain','rain.1h':'rain','rain.24h':'rain','rain.rate':'rain','rain.yesterday':'rain','rain.week':'rain','rain.month':'rain','rain.year':'rain',rain_event:'rain','rain.last':'rain',rain_event_start:'rain',
'temp.min_today':'stat','temp.max_today':'stat','gust.max_today':'stat','sun.today':'stat','sun.yesterday':'stat',
warn_frost:'warn',warn_fog:'warn',warn_sultry:'warn',
press:'press',qnh:'press','qnh.trend3h':'press',ptend_text:'press',weather_trend:'press',
uv:'light',lux:'light',solar:'light',sun:'light'};
var TV_SGQ={temperature:'th',humidity:'th',vpd:'th',pressure:'press',wind_speed:'wind',precipitation:'rain',precipitation_rate:'rain',uv_index:'light',illuminance:'light',irradiance:'light'};
var TV_SGO=['th','press','wind','rain','light','stat','warn'];
function tvSgOf(v){return TV_SG[v[1]]||TV_SG[v[1].split('.')[0]]||TV_SGQ[v[3]]||null;}
function tvLi(n,last){if(!n.c)return'<li class="tvv'+(last?' tvl':'')+'"'+(n.q?' data-q="'+valsEsc(n.q)+'"':'')+'>'+n.h+'</li>';
return'<li class="tvn'+(last?' tvl':'')+'" data-k="'+n.k+'"><div class="tvh"><button type="button" class="tvx" data-k="'+n.k+'" aria-expanded="'+!!n.open+'"></button>'+n.h+'</div>'+tvUl(n.c,!n.open)+'</li>';}
function tvUl(c,hide){var h='<ul'+(hide?' hidden':'')+'>';c.forEach(function(x,j){h+=tvLi(x,j===c.length-1);});return h+'</ul>';}
function tvHtml(T){return tvUl(T,false).replace('<ul','<ul class="tvt"');}
function tvGroups(V){var top=[],by={};V.forEach(function(v,i){var si=v[2],n=by[si];if(!n){n=by[si]={si:si,st:v[0].indexOf('station.')===0,kids:[],items:[],all:[]};top.push(n);}
n.all.push(i);var g=n.st?tvSgOf(v):null;if(!g){n.items.push(i);return;}
var c=null;n.kids.forEach(function(x){if(x.g===g)c=x;});if(!c){c={g:g,all:[],items:[]};n.kids.push(c);}c.all.push(i);c.items.push(i);});
top.forEach(function(n){n.kids.sort(function(a,b){return TV_SGO.indexOf(a.g)-TV_SGO.indexOf(b.g);});});return top;}
function valsBadges(m){var n=['MQTT','HA','InfluxDB','/metrics','Loxone'],o=[];for(var i=0;i<5;i++)if(m>>i&1)o.push(n[i]);return o.length?o.join(' &middot; '):'&ndash;';}
function valsAggKeys(mask){var k=['mean','sum','min','max'],o=[];for(var i=0;i<4;i++)if(mask>>i&1)o.push(k[i]);return o;}
function valsHead(si,S,L,n){var s=S[si],nm=s[1].slice(s[0].length).replace(/^ · /,'');
return'<b>'+valsEsc(s[0])+'</b>'+(nm?' '+valsEsc(nm):'')+(si?(s[2]&&L.k&&L.k[s[2]]?' <small class="dim">'+valsEsc(L.k[s[2]])+'</small>':''):' <span class="dim">'+L.st+'</span>')+' <small class="dim tvcnt">'+n+'</small>';}
var UNIT_OPTS={t:[[0,'\u00b0C'],[1,'\u00b0F']],s:[[0,'m/s'],[2,'km/h'],[3,'mph'],[4,'kn']],r:[[0,'mm'],[5,'in']],p:[[0,'hPa'],[6,'inHg']]};
var UNIT_Q={temperature:'t',wind_speed:'s',precipitation:'r',precipitation_rate:'r',pressure:'p'};
function valsUnitSel(id,q,u){var k=UNIT_Q[q];if(!k)return'';var h='<select name="vu_'+id+'" class="vusel">';
UNIT_OPTS[k].forEach(function(o){h+='<option value="'+o[0]+'"'+(o[0]===u?' selected':'')+'>'+o[1]+'</option>';});return h+'</select>';}
function valsKindSel(id,k,L){var h='<select name="vk_'+id+'">';L.kn.forEach(function(n,i){h+='<option value="'+i+'"'+(i===k?' selected':'')+'>'+valsEsc(n)+'</option>';});return h+'</select>';}
function valsCorr(id,c,L,q,k){var p=c?c.split('|'):['',''],u=(typeof QU!=='undefined'&&QU[q])||'',ut=u?' <small class="dim vcu" title="'+valsEsc(L.cu)+'">'+valsEsc(u)+'</small>':'';
var b=' <span class="vc'+(c?' on':'')+'"><button type="button" class="sb vcb" title="'+valsEsc(k==='dir'?L.cd:L.cr)+'">&plusmn;</button><span class="vcf">';
if(k==='dir')return b+'<input type="hidden" name="vf_'+id+'" value="">'+valsEsc(L.ca)+' <input name="vd_'+id+'" size="4" placeholder="0" value="'+p[1]+'" title="'+valsEsc(L.cd)+'">&deg;</span></span>';
return b+'&times;<input name="vf_'+id+'" size="5" placeholder="1" value="'+p[0]+'"> +<input name="vd_'+id+'" size="5" placeholder="0" value="'+p[1]+'">'+ut+'</span></span>';}
function valsSrc(sr,V,S,L){var x=(V||[]).filter(function(y){return y[0]===sr;})[0];
return x?'<br><small class="dim" title="'+valsEsc(L.sh)+'">'+valsEsc(L.sr)+' <a href="#" class="vsrc" data-to="'+valsEsc(sr)+'">'+valsEsc(S[x[2]][1])+' &middot; '+valsEsc(x[1])+'</a></small>':'';}
function valsRow(v,S,QN,L,V){var f=v[4],id=valsId(v[0]),xi=11,cc=f&2048?v[xi++]:'',sr=f&262144?v[xi++]:'',h='<div class="vr" data-r="'+valsEsc(v[0])+'"><span class="vk">'+valsEsc(v[1])+(f&2048?valsCorr(id,cc,L,v[3],v[1]):'')+(sr?valsSrc(sr,V,S,L):'')+'</span><span>'+v[6]+'</span>';
h+='<small>'+valsBadges(v[10]|0)+'</small><span>';
if(f&8)h+='<select name="vq_'+id+'" class="vqsel" data-v="'+v[3]+'"></select>';
if(f&1024)h+='<br>'+valsKindSel(id,v[xi]|0,L)+' <span class="vus">'+valsUnitSel(id,v[3],v[xi+1]|0)+'</span>';
else{h+=valsEsc(QN[v[3]]||'');if(f&256)h+=' <a href="#compsens" class="dim">&rarr; '+L.cs+'</a>';
if(v[9])h+='<br><small class="dim">'+(f&512?'<code>'+valsEsc(v[9])+'</code>':valsEsc(v[9]))+'</small>';}
h+='</span><span class="vh">';
if(f&64){
if(f&2)h+='<input type="checkbox" checked disabled title="'+valsEsc(L.lk)+'"><input type="hidden" name="vh_'+id+'" value="1">';
else h+='<input type="checkbox" name="vh_'+id+'"'+(f&1?' checked':'')+'><input type="hidden" name="vh_'+id+'" value="0">';
h+=' <button class="sb vhc" name="dhnew" value="'+valsEsc(v[0])+'" title="'+valsEsc(L.ch)+'" data-rec="'+(f&1)+'"'+(f&1?'':' hidden')+'>&#128200;</button>';
h+=' <small class="dim">'+v[5]+' KB</small><small class="dim vhm" style="display:block"></small>';
var a=valsAggKeys(v[8]),x='';
if(a.length>1)x+='<select name="va_'+id+'" class="hsel" data-a="'+a.join(' ')+'" data-v="'+(v[7]>=0?['mean','sum','min','max'][v[7]]:'')+'"></select>';
if(f&16)x+=' <label class="dim"><input type="checkbox" name="vb_'+id+'"'+(f&32?' checked':'')+'><input type="hidden" name="vb_'+id+'" value="0"> '+valsEsc(L.bd)+'</label>';
if(x)h+='<span class="vh2'+(f&3?' on':'')+'">'+x+'</span>';}
return h+'</span><span class="vw"></span><small class="vwm dim"></small></div>';}
function valsTree(V,S,QN,L){return tvGroups(V).map(function(n){
var leaf=function(i){return{h:valsRow(V[i],S,QN,L,V),q:(S[V[i][2]][0]+'.'+V[i][1]).toLowerCase()};};
var c=n.kids.map(function(g){return{k:'v'+n.si+g.g,h:'<b>'+valsEsc(L.sg&&L.sg[g.g]||g.g)+'</b> <small class="dim tvcnt">'+g.all.length+'</small>',open:true,c:g.items.map(leaf)};});
return{k:'v'+n.si,h:valsHead(n.si,S,L,n.all.length),open:n.st,c:c.concat(n.items.map(leaf))};});}
// PURE-END
function valsTable(C){var d=document,B=d.getElementById('vbody');
B.innerHTML=tvHtml(valsTree(C.V,C.S,C.QN,C.L));
B.querySelectorAll('.tvx').forEach(function(b){b.setAttribute('data-o',b.getAttribute('aria-expanded')==='true'?'1':'0');});
tvWire(B,function(b){tvToggle(b);b.setAttribute('data-o',b.getAttribute('aria-expanded')==='true'?'1':'0');});
B.addEventListener('click',function(e){var b=e.target;if(b.classList&&b.classList.contains('vcb'))b.parentNode.classList.toggle('on');
if(b.className!=='vsrc')return;e.preventDefault();var r=B.querySelector('.vr[data-r="'+CSS.escape(b.dataset.to)+'"]');if(!r)return;
for(var li=r.closest('.tvn');li;li=li.parentNode.closest('.tvn')){var x=li.querySelector('.tvx');tvToggle(x,true);x.setAttribute('data-o','1');}
r.scrollIntoView({block:'center'});r.classList.add('vflash');setTimeout(function(){r.classList.remove('vflash');},2500);});
B.addEventListener('change',function(e){var t=e.target;if((t.name||'').indexOf('vq_')===0){var us=t.parentNode.querySelector('.vus');if(us)us.innerHTML=valsUnitSel(t.name.slice(3),t.value,0);return;}
if(t.type!=='checkbox'||(t.name||'').indexOf('vh_')!==0)return;var w=t.parentNode.querySelector('.vh2');if(w)w.classList.toggle('on',t.checked);
var b=t.parentNode.querySelector('.vhc'),m=t.parentNode.querySelector('.vhm'),r=b&&b.getAttribute('data-rec')==='1';
if(b){b.hidden=!t.checked&&!r;b.disabled=t.checked!==r;m.textContent=t.checked===r?'':t.checked?C.L.hs:C.L.hu;}B.setAttribute('data-last',t.closest('.vr').getAttribute('data-r'));});
var qi=d.getElementById('vsearch');if(qi)qi.addEventListener('input',function(){tvFilter(B,qi.value);});
var q=d.getElementById('vqt').innerHTML,g=d.getElementById('hagg').innerHTML;
B.querySelectorAll('select.vqsel').forEach(function(s){s.innerHTML=q;s.value=s.getAttribute('data-v');var o=s.options[s.selectedIndex];if(o)o.defaultSelected=true;});
B.querySelectorAll('select.hsel').forEach(function(s){s.innerHTML=g;var ok=' '+s.getAttribute('data-a')+' ',v=s.getAttribute('data-v');
Array.prototype.slice.call(s.options).forEach(function(o){if(o.value&&ok.indexOf(' '+o.value+' ')<0)o.remove();});
s.value=v;var c=s.options[s.selectedIndex];if(c)c.defaultSelected=true;});
if(window.recCol)recCol(B,C);if(window.valsExtra)valsExtra(B,C);if(window.vhBack)vhBack(B);}
)JS";

// The station value selects (Values -> Computation -> Station values): every select holds only its current choice; the options are
// built from SSEL (the text of each sensor, by internal ID), the select's data-s (the IDs whose values it offers), data-w (of
// these, the IDs offered as a whole sensor; absent = all of data-s), the page's VALS (the values
// whose quantity is data-q) and S (the sensor labels). The field names and values are the stored references ("auto", "@iid",
// "@iid.key", "").
static const char STATION_SELECT_JS[] = R"JS(
// PURE-BEGIN
function stOptions(cur,q,ids,auto,SSEL,V,S,L,c0,wids){
function o(v,t,sel){return'<option value="'+valsEsc(v)+'"'+(sel?' selected':'')+'>'+t+'</option>';}
var h=o('auto',auto,cur==='auto'),k,v,last=-1,any=false,found=cur===''||cur==='auto';
var g='';(wids||ids).forEach(function(id){if(SSEL[id]){g+=o('@'+id,SSEL[id],cur==='@'+id);if(cur==='@'+id)found=true;}});
if(g)h+='<optgroup label="'+valsEsc(L.gs)+'">'+g+'</optgroup>';
if(q)V.forEach(function(x){if(x[3]!==q||x[2]===0)return;var id=x[0].slice(1,x[0].indexOf('.'));if(ids.indexOf(id)<0)return;
if(x[2]!==last){if(any)h+='</optgroup>';last=x[2];any=true;h+='<optgroup label="'+valsEsc(L.gv+': '+S[x[2]][1])+'">';}
h+=o(x[0],valsEsc(S[x[2]][0]+'.'+x[1])+' &middot; '+x[6],cur===x[0]);if(cur===x[0])found=true;});
if(any)h+='</optgroup>';
if(!found&&c0)h+=o(cur,c0,true);
return h+o('',L.off,cur==='');}
function stDerived(V,S,src){var h='';V.forEach(function(x){if(x[2]!==0||src.indexOf(x[1])>=0)return;
h+='<tr><td><code>'+valsEsc(S[0][0]+'.'+x[1])+'</code></td><td class="dim">'+(x[9]?(x[4]&512?'<code>'+valsEsc(x[9])+'</code>':valsEsc(x[9])):'')+'</td><td>'+x[6]+'</td></tr>';});return h;}
// PURE-END
function stationSelects(C){document.getElementById('stder').innerHTML=stDerived(C.V,C.S,['temp','hum','press','wind','rain','uv','lux','dew','feels','vpd','cloudbase','qnh']);document.querySelectorAll('td.dfv').forEach(function(td){C.V.forEach(function(x){if(x[2]===0&&x[1]===td.getAttribute('data-k'))td.innerHTML=x[6];});});document.querySelectorAll('select.svsel').forEach(function(s){var cur=s.getAttribute('data-cur'),ids=s.getAttribute('data-s')?s.getAttribute('data-s').split(','):[];
var c0=cur&&cur!=='auto'?s.options[0].innerHTML:'';
var w=s.getAttribute('data-w');s.innerHTML=stOptions(cur,s.getAttribute('data-q'),ids,s.getAttribute('data-auto'),C.SSEL,C.V,C.S,C.L,c0,w===null?null:w?w.split(','):[]);s.value=cur;
var x=s.options[s.selectedIndex];if(x)x.defaultSelected=true;});}
)JS";

// Value selects that hold only their current choice (class vlazy, data-cur, optional data-q = the quantity keys offered, a first
// option with the value "" = none): filled from VALS / SENS on load and for a slot made from a template (alarm rules, the template
// chooser of the computed values); data-st = the station's own values are offered too (the virtual sensors). A stored choice that is not offered stays as the server wrote it.
static const char VALS_LAZY_JS[] = R"JS(
function lazyFill(root){root.querySelectorAll('select.vlazy').forEach(function(s){var c=s.getAttribute('data-cur')||'',qs=s.getAttribute('data-q'),qa=qs?qs.split(','):null,st=s.hasAttribute('data-st'),e0='',k0='',i;
var kp='';for(i=0;i<s.options.length;i++){if(s.options[i].value==='')e0=s.options[i].outerHTML;else if(s.options[i].hasAttribute('data-keep'))kp+=s.options[i].outerHTML;else if(s.options[i].value===c)k0=s.options[i].outerHTML;}
var h=e0+kp,last=-1,any=false;
VALS.forEach(function(x){if((x[2]===0&&!st)||(qa&&qa.indexOf(x[3])<0))return;
if(x[2]!==last){if(any)h+='</optgroup>';last=x[2];any=true;h+='<optgroup label="'+valsEsc(SENS[x[2]][1])+'">';}
h+='<option value="'+valsEsc(x[0])+'">'+valsEsc(SENS[x[2]][0]+'.'+x[1])+' &middot; '+x[6]+'</option>';});
if(any)h+='</optgroup>';
if(c&&k0&&h.indexOf('value="'+valsEsc(c)+'"')<0)h+=k0;
s.innerHTML=h;s.value=c;var o=s.options[s.selectedIndex];if(o)o.defaultSelected=true;});}
(window.wnAdded=window.wnAdded||[]).push(lazyFill);document.addEventListener('DOMContentLoaded',function(){lazyFill(document);});
)JS";
