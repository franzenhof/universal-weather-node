#pragma once
// The views in the settings page (step 4e/6, docs/design/inputs-values-outputs.md V13). Data from the page: VIEWS (every view once: name, kinds
// mask, backing, label) and VALS (flags 12-15: the kind, the sliding-window tick, "offers views"), the texts in VIEWL.
//  - a view select after every value select (class vlazy): the kind's views; the choice is written into the select's selected option.
//    A base row without a number of its own (VALS flag 524288: station.sun, station.wind_run) has no "none" view: choosing it takes its
//    first view (a stored ref without a view keeps its "none" until changed)
//    (value "<ref>.<view>"), so the form posts the stored ref as before; a window view of a value without window and history ticks its
//    "Sliding views" box (Values tab) by script
//  - the Values tab: per row the box of the column "Sliding" (posted as vw_<owner>_<key> = 1 / 0 only when changed), the "Views" list fetched from
//    /api/views (every view with its value and where it comes from, or why it has none), the memory of a ticked row (column "Memory") and
//    below the list the sum of the ticked rows against the budget (red when over: the firmware's vwBudget() / VW_MAX, one window = vwCost())
// The functions between the PURE markers need no DOM (test/views_ui.test.js).
static const char VIEWS_UI_JS[] = R"JS(
// PURE-BEGIN
function vwKind(x){return x[4]>>12&3;}
function vwOffer(VW,kind){return VW.filter(function(w){return w[1]>>kind&1;});}
function vwNeedsWindow(w,rec){return w[2]===1||(w[2]===2&&!rec);}
function vwSplit(ref,M,VW){if(M[ref])return[ref,''];var i=ref.lastIndexOf('.');if(i<0)return[ref,''];var b=ref.slice(0,i),n=ref.slice(i+1);
return M[b]&&M[b][4]&32768&&VW.some(function(w){return w[0]===n;})?[b,n]:[ref,''];}
function vwOpts(VW,kind,cur,none){var h=none===null?'':'<option value="">'+valsEsc(none)+'</option>';vwOffer(VW,kind).forEach(function(w){h+='<option value="'+w[0]+'"'+(w[0]===cur?' selected':'')+'>'+valsEsc(w[3])+'</option>';});return h;}
function vwList(j,VW,L){var o=(j.values||[])[0];if(!o||o.error)return valsEsc(L.er);var lab={};VW.forEach(function(w){lab[w[0]]=w[3];});var h='<table>';
(o.views||[]).forEach(function(x){h+='<tr><td>'+valsEsc(lab[x.view]||x.view)+'</td><td>'+(x.value===undefined?'&ndash;':Math.round(x.value*1000)/1000)+'</td><td class="dim">'+valsEsc(x.source?L.sr[x.source]:L.wy[x.reason]||x.reason||'')+'</td></tr>';});return h+'</table>';}
function vwKbText(c){return'\u2248 '+Math.round(c/102.4)/10+' KB';}
function vwSum(n,c,bu,mx){var b=n*c;return{kb:String(Math.round(b/102.4)/10),of:String(Math.round(bu/1024)),over:b>bu||n>mx};}
// PURE-END
function viewSelects(root){if(!window.VIEWS)return;var M={},L=window.VIEWL||{};VALS.forEach(function(x){M[x[0]]=x;});
root.querySelectorAll('select.vlazy').forEach(function(s){if(s._vw)return;s._vw=1;var d=document,v=d.createElement('select'),n=d.createElement('small');v.className='vview';v.hidden=true;n.className='dim';
s.parentNode.insertBefore(n,s.nextSibling);s.parentNode.insertBefore(v,n);
function restore(){s.querySelectorAll('option[data-b]').forEach(function(o){o.value=o.getAttribute('data-b');o.removeAttribute('data-b');});}
function setup(first){var o=s.options[s.selectedIndex];n.textContent='';if(!o){v.hidden=true;return;}var sp=vwSplit(o.getAttribute('data-b')||o.value,M,VIEWS),x=M[sp[0]];
if(!x||!(x[4]&32768)){v.hidden=true;return;}
if(first&&sp[1]){var b=null;Array.prototype.forEach.call(s.options,function(q){if(q.value===sp[0])b=q;});if(b){o.remove();b.selected=true;b.defaultSelected=true;o=b;}else{o.setAttribute('data-b',sp[0]);}}
var bo=x[4]&524288;v.innerHTML=vwOpts(VIEWS,vwKind(x),sp[1],bo&&!(first&&!sp[1])?null:L.n);v.value=sp[1];v.hidden=false;
if(bo&&!first&&!v.value&&v.options.length){v.selectedIndex=0;v.dispatchEvent(new Event('change'));}}
s.addEventListener('change',function(){restore();setup(false);});
v.addEventListener('change',function(){var o=s.options[s.selectedIndex];if(!o)return;var b=o.getAttribute('data-b')||o.value;o.setAttribute('data-b',b);o.value=v.value?b+'.'+v.value:b;
var x=M[b],w=VIEWS.filter(function(q){return q[0]===v.value;})[0];n.textContent='';
if(w&&x&&vwNeedsWindow(w,x[4]&1)){var t=d.querySelector('input.vwt[data-r="'+b+'"]');if(t){if(!t.checked){t.checked=true;t.dispatchEvent(new Event('change',{bubbles:true}));}n.textContent=' '+L.w;}}
s.dispatchEvent(new Event('input',{bubbles:true}));});
setup(true);});}
(window.wnAdded=window.wnAdded||[]).push(viewSelects);document.addEventListener('DOMContentLoaded',function(){viewSelects(document);});
document.addEventListener('click',function(e){if(e.target.closest&&e.target.closest('button[data-defmap]'))document.querySelectorAll('select.vlazy option[data-b]').forEach(function(o){o.value=o.getAttribute('data-b');o.removeAttribute('data-b');});},true);
// The Values tab (called by valsTable): the box and the list per row that offers views.
function valsExtra(B,C){var L=C.L.vw,M={};C.V.forEach(function(x){M[x[0]]=x;});
B.querySelectorAll('.vr[data-r]').forEach(function(r){var ref=r.getAttribute('data-r'),x=M[ref];if(!x||!(x[4]&32768))return;
var on=!!(x[4]&16384);r.querySelector('.vw').innerHTML='<input type="checkbox" class="vwt" title="'+valsEsc(L.h)+'" data-r="'+valsEsc(ref)+'" data-id="'+valsId(ref)+'"'+(on?' checked':'')+'> <button type="button" class="sb vvb">'+valsEsc(L.b)+'</button>';
r.querySelector('.vwm').textContent=on?vwKbText(L.c):'';r.insertAdjacentHTML('afterend','<div class="vvl dim" hidden></div>');});
function sum(){var s=vwSum(B.querySelectorAll('input.vwt:checked').length,L.c,L.bu,L.mx),e=document.getElementById('vwsum');if(e){e.textContent=L.sum.replace('{0}',s.kb).replace('{1}',s.of);e.classList.toggle('over',s.over);}}
B.addEventListener('change',function(e){var t=e.target;if(!t.classList||!t.classList.contains('vwt'))return;t.closest('.vr').querySelector('.vwm').textContent=t.checked?vwKbText(L.c):'';sum();});sum();
B.addEventListener('click',function(e){var b=e.target;if(!b.classList||!b.classList.contains('vvb'))return;var r=b.closest('.vr'),l=r.nextElementSibling;l.hidden=!l.hidden;if(l.hidden||l.getAttribute('data-f'))return;l.setAttribute('data-f','1');
fetch('/api/views?v='+encodeURIComponent(r.getAttribute('data-r')),{credentials:'same-origin'}).then(function(q){return q.json();}).then(function(j){l.innerHTML=vwList(j,VIEWS,L);}).catch(function(){l.textContent=L.er;l.removeAttribute('data-f');});});
var f=B.closest('form');if(f)f.addEventListener('submit',function(){f.querySelectorAll('input.vwpost').forEach(function(x){x.remove();});
B.querySelectorAll('input.vwt').forEach(function(t){if(t.checked===t.defaultChecked)return;var i=document.createElement('input');i.type='hidden';i.className='vwpost';i.name='vw_'+t.getAttribute('data-id');i.value=t.checked?'1':'0';f.appendChild(i);});});}
)JS";
