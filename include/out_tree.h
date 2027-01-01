#pragma once
// The selection trees of the free outputs (Settings -> Outputs; step 4c-2 K8): one per output (MQTT data, Home Assistant, Loxone,
// InfluxDB, /metrics), built in the browser from the page's VALS data when the output's section is opened. A sensor (and the station)
// is a collapsible node (closed at first, a count "48 of 55" next to it) with a tri-state box that ticks its whole subtree (a convenience of
// the page: new values later follow today's output); the station's values are sorted into sub-groups by OB_SG below (the one table of that
// mapping, docs/design/inputs-values-outputs.md); every value is a box with its current value after the name; a search field filters the
// values by name. A base row without a number of its own (flag 524288: station.sun, station.wind_run) has no box, only its views, and
// counts in no group. The state starts from VALS[i][10] (the outputs that send the value now, a bit per output) and only the boxes that changed are
// posted, as ob_<output>_<owner>_<key> = 1 / 0 (src/out_names.h obParseField()). Home Assistant: "Like MQTT" copies the MQTT state,
// the tree is greyed out while MQTT is off. The tree is nested <ul> / <li> with CSS-drawn tree lines
// (the shared tree of vals_table.h: tvHtml, tvWire; lines in web_api.cpp PAGE_CSS); a node's row: the boxed +/- expander on the
// line (a button, aria-expanded), the tri-state box, the name, the count right-aligned. The state lives in OBS: a change redraws the tree. The functions between the PURE markers need no DOM (test/out_tree.test.js).
static const char OUT_TREE_JS[] = R"JS(
// PURE-BEGIN
var OB_KEYS=['mqtt','ha','influx','metrics','loxone'];
var OB_SG=TV_SG,OB_SGO=TV_SGO;   // the station's sub-groups: one table (vals_table.h)
function obState(V,bit,VS){var s={};V.forEach(function(v){s[valsId(v[0])]=(v[10]>>bit&1)===1;});Object.keys(VS||{}).forEach(function(k){s[k]=(VS[k]>>bit&1)===1;});return s;}
function obChanged(V,init,cur,o){var r=[];Object.keys(cur).forEach(function(id){if(!!init[id]!==!!cur[id])r.push([o+'_'+id,cur[id]?'1':'0']);});return r;}
function obIdxState(V,cur,idx){var on=0;idx.forEach(function(i){if(cur[valsId(V[i][0])])on++;});return on===0?0:on===idx.length?1:2;}
function obCount(V,cur,idx){var on=0;idx.forEach(function(i){if(cur[valsId(V[i][0])])on++;});return [on,idx.length];}
function obTree(V,S){var top=[],by={};
V.forEach(function(v,i){var si=v[2],n=by[si];if(!n){n=by[si]={k:'s'+si,name:S[si][0],sub:S[si][1].slice(S[si][0].length).replace(/^ · /,''),kids:[],items:[],all:[],st:v[0].indexOf('station.')===0};top.push(n);}
var bo=v[4]&524288;if(!bo)n.all.push(i);var g=n.st?tvSgOf(v):null;
if(!g){n.items.push(i);return;}
var k=n.k+g,c=null;n.kids.forEach(function(x){if(x.k===k)c=x;});if(!c){c={k:k,name:g,all:[],items:[]};n.kids.push(c);}if(!bo)c.all.push(i);c.items.push(i);});
top.forEach(function(n){n.kids.sort(function(a,b){return OB_SGO.indexOf(a.name)-OB_SGO.indexOf(b.name);});});
return top;}
function obNodes(T){var m={};T.forEach(function(n){m[n.k]=n;n.kids.forEach(function(c){m[c.k]=c;});});return m;}
function obMatch(V,S,i,q){return !q||(S[V[i][2]][0]+'.'+V[i][1]).toLowerCase().indexOf(q)>=0;}
function obLeaf(V,i,cur,open,VW){var v=V[i],id=valsId(v[0]),h=v[4]&524288?'<span>'+valsEsc(v[1])+'</span>':'<label><input type="checkbox" class="obc" data-i="'+i+'"'+(cur[id]?' checked':'')+'> '+valsEsc(v[1])+(v[6]?' <small class="dim">'+v[6]+'</small>':'')+'</label>';
if(!(v[4]&32768)||!VW||!open)return{h:h};var k='x'+i,c=[];
if(open[k])VW.forEach(function(w){if(!(w[1]>>(v[4]>>12&3)&1))return;var d=id+'.'+w[0];c.push({h:'<label><input type="checkbox" class="obc" data-v="'+d+'"'+(cur[d]?' checked':'')+'> '+valsEsc(w[3])+'</label>'});});
return{k:k,open:!!open[k],c:c,h:h};}
function obVis(V,S,n,q){return n.all.concat(n.items||[]).some(function(i){return obMatch(V,S,i,q);})||(n.kids||[]).some(function(k){return obVis(V,S,k,q);});}
function obNode(V,S,n,cur,open,q,L,sub,VW){if(!obVis(V,S,n,q))return null;
var st=obIdxState(V,cur,n.all),ct=obCount(V,cur,n.all),nm=sub?(L.sg&&L.sg[n.name]||n.name):n.name,c=[];
(n.kids||[]).forEach(function(k){var x=obNode(V,S,k,cur,open,q,L,true,VW);if(x)c.push(x);});
n.items.forEach(function(i){if(obMatch(V,S,i,q))c.push(obLeaf(V,i,cur,open,VW));});
return{k:n.k,open:!!q||!!open[n.k],c:c,h:'<label title="'+valsEsc(L.g||'')+'"><input type="checkbox" class="obg" data-k="'+n.k+'"'+(st===1?' checked':'')+(st===2?' data-mix="1"':'')+'> <b>'+valsEsc(nm)+'</b></label>'+(n.sub?' <small class="dim">'+valsEsc(n.sub)+'</small>':'')+' <small class="dim tvcnt">'+valsEsc((L.c||'{0}/{1}').replace('{0}',ct[0]).replace('{1}',ct[1]))+'</small>'};}
function obTreeHtml(V,S,cur,open,q,L,VW){q=(q||'').toLowerCase();var T=[];obTree(V,S).forEach(function(n){var x=obNode(V,S,n,cur,open||{},q,L||{},false,VW);if(x)T.push(x);});return tvHtml(T);}
// PURE-END
// The tree in the page: an expander opens / closes its node (no redraw: what was typed stays); tvLast marks the last visible child.
function tvLast(r){r.querySelectorAll('ul').forEach(function(u){var l=null;Array.prototype.forEach.call(u.children,function(li){li.classList.remove('tvl');if(!li.hidden)l=li;});if(l)l.classList.add('tvl');});}
function tvToggle(b,open){var u=b.parentNode.nextElementSibling;if(!u)return;if(open===undefined)open=u.hidden;u.hidden=!open;b.setAttribute('aria-expanded',open);}
function tvWire(r,fn){r.addEventListener('click',function(e){var b=e.target;if(!b.classList.contains('tvx'))return;if(fn)fn(b);else tvToggle(b);});}
// The search: hides the leaves whose "sensor.key" does not contain q and the nodes left empty, opens what matches; empty = as before.
function tvFilter(r,q){q=q.toLowerCase();r.querySelectorAll('li.tvv').forEach(function(li){li.hidden=!!q&&(li.getAttribute('data-q')||'').indexOf(q)<0;});
Array.prototype.slice.call(r.querySelectorAll('li.tvn')).reverse().forEach(function(li){var u=li.querySelector('ul'),any=Array.prototype.some.call(u.children,function(c){return!c.hidden;});
li.hidden=!!q&&!any;var b=li.querySelector('.tvx');if(q){if(any)tvToggle(b,true);}else tvToggle(b,b.getAttribute('data-o')==='1');});tvLast(r);}
function outTrees(V,S){var d=document,OBS={},OB0={},OPEN={},Q={},built={},T=obTree(V,S),NM=obNodes(T);
function mqttOn(){var c=d.querySelector('[name=mqtten][type=checkbox]');return !c||c.checked;}
function needs(){d.querySelectorAll('.otree[data-needs]').forEach(function(t){var on=mqttOn();t.classList.toggle('obdis',!on);var p=t.querySelector('.obneeds');if(p)p.hidden=on;});}
function lab(t){var L={g:t.getAttribute('data-g'),c:t.getAttribute('data-c'),sg:{}};(t.getAttribute('data-sg')||'').split('|').forEach(function(n,i){L.sg[OB_SGO[i]]=n;});return L;}
function draw(t){var o=t.getAttribute('data-o'),b=t.querySelector('.obbody');b.className='obbody';b.innerHTML=obTreeHtml(V,S,OBS[o],OPEN[o],Q[o],lab(t),window.VIEWS);
b.querySelectorAll('.obg[data-mix]').forEach(function(c){c.indeterminate=true;});}
function build(t){var o=t.getAttribute('data-o');if(built[o])return;built[o]=true;var bit=OB_KEYS.indexOf(o);OBS[o]=obState(V,bit,window.VSEL);OB0[o]=obState(V,bit,window.VSEL);OPEN[o]={};Q[o]='';draw(t);}
d.querySelectorAll('.otree').forEach(function(t){var det=t.closest('details');
if(!det||det.open)build(t);else det.addEventListener('toggle',function(){if(det.open)build(t);});
t.addEventListener('change',function(e){var c=e.target,o=t.getAttribute('data-o');if(!built[o])return;
if(c.classList.contains('obc')){OBS[o][c.getAttribute('data-v')||valsId(V[+c.getAttribute('data-i')][0])]=c.checked;}
else if(c.classList.contains('obg')){var n=NM[c.getAttribute('data-k')];if(n)n.all.forEach(function(i){OBS[o][valsId(V[i][0])]=c.checked;});}
else return;
draw(t);});
tvWire(t,function(b){var o=t.getAttribute('data-o'),k=b.getAttribute('data-k');if(!built[o])return;OPEN[o][k]=!OPEN[o][k];draw(t);var f=t.querySelector('.tvx[data-k="'+k+'"]');if(f)f.focus();});
var qi=t.querySelector('.obq');if(qi)qi.addEventListener('input',function(){var o=t.getAttribute('data-o');if(!built[o])return;Q[o]=qi.value;draw(t);});
var like=t.querySelector('.oblike');
if(like)like.addEventListener('click',function(){var m=d.querySelector('.otree[data-o=mqtt]');if(m)build(m);build(t);
Object.keys(OBS.mqtt).forEach(function(k){OBS.ha[k]=!!OBS.mqtt[k];});draw(t);});});
var mc=d.querySelector('[name=mqtten][type=checkbox]');if(mc)mc.addEventListener('change',needs);needs();
var f=d.querySelector('.otree')&&d.querySelector('.otree').closest('form');
if(f)f.addEventListener('submit',function(){f.querySelectorAll('input.obpost').forEach(function(x){x.remove();});
OB_KEYS.forEach(function(o){if(!built[o])return;obChanged(V,OB0[o],OBS[o],o).forEach(function(p){var i=d.createElement('input');i.type='hidden';i.className='obpost';i.name='ob_'+p[0];i.value=p[1];f.appendChild(i);});});});}
document.addEventListener('DOMContentLoaded',function(){if(window.VALS&&window.SENS)outTrees(VALS,SENS);});
)JS";
