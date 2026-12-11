#pragma once
// The records column of the value list (Settings -> Values, records.h; 4.1.0 decision 9), part of the cached /api/settings/ui.js
// (its own script: the value list's stays within its budget). Called by valsTable (vals_table.h) once the rows are built:
//  - per row a cell before the column Sliding: a box for a numeric measurement (VALS flag 64 = recordable, kind measurement or wind
//    speed); the station's five checked and disabled (SVF_REC_LOCK); a box that is not ticked stays disabled while the row's
//    history is off (records are refilled from and rebuilt with the history)
//  - posted as vr_<owner>_<key> = 1 / 0 only when changed (like the sliding views); below the list the count against the limit and,
//    while a ticked box was unticked, the note that its records go at Save
// The functions between the PURE markers need no DOM (test/rec_ui.test.js).
static const char REC_UI_JS[] = R"JS(
// PURE-BEGIN
function recOk(f){var k=f>>12&3;return!!(f&64)&&(k===0||k===3);}
function recCell(x,L){var f=x[4],on=!!(f&65536);if(f&131072)return'<input type="checkbox" checked disabled title="'+valsEsc(L.lk)+'">';
if(!on&&!recOk(f))return'';
return'<input type="checkbox" class="vrt" data-id="'+valsId(x[0])+'" title="'+valsEsc(on||f&1?L.h:L.nh)+'"'+(on?' checked':'')+(on||f&1?'':' disabled')+'>';}
function recSum(n,mx,L,drop){return L.sum.replace('{0}',n).replace('{1}',mx)+(drop?' · '+L.dr:'');}
// PURE-END
function recCol(B,C){var L=C.L.rc,M={};if(!L)return;C.V.forEach(function(x){M[x[0]]=x;});
B.querySelectorAll('.vr[data-r]').forEach(function(r){var x=M[r.getAttribute('data-r')];r.querySelector('.vw').insertAdjacentHTML('beforebegin','<span class="vrc">'+(x?recCell(x,L):'')+'</span>');});
function sum(){var e=document.getElementById('recsum'),d=false;B.querySelectorAll('input.vrt').forEach(function(t){if(t.defaultChecked&&!t.checked)d=true;});
var n=B.querySelectorAll('.vrc input:checked').length;if(e){e.textContent=recSum(n,L.mx,L,d);e.classList.toggle('over',n>L.mx);}}
B.addEventListener('change',function(e){var t=e.target;if(t.type!=='checkbox')return;
if((t.name||'').indexOf('vh_')===0){var b=t.closest('.vr').querySelector('input.vrt');if(b&&!b.checked){b.disabled=!t.checked;b.title=t.checked?L.h:L.nh;}}sum();});sum();
var f=B.closest('form');if(f)f.addEventListener('submit',function(){f.querySelectorAll('input.vrpost').forEach(function(x){x.remove();});
B.querySelectorAll('input.vrt').forEach(function(t){if(t.checked===t.defaultChecked)return;var i=document.createElement('input');i.type='hidden';i.className='vrpost';i.name='vr_'+t.getAttribute('data-id');i.value=t.checked?'1':'0';f.appendChild(i);});});}
)JS";
