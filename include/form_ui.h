#pragma once
// Small helpers of the settings form, part of the cached /api/settings/ui.js:
//  - key inputs of the own calculations, filtered while typing to what the firmware accepts, other characters refused with a short
//    hint under the field for 3 s (window.KEYH / window.IDH); maxlength stops at the length; the firmware still checks on save:
//    class cvk (a value key, compKeyCheck): upper case -> lower case, space and '-' -> '_'; a leading digit / '_' and a doubled '_'
//    are refused; a trailing '_' goes when the field is left.
//    class cgid (the custom ID of a new group, lsCustomIdCheck - the same rule as every sensor's custom ID): a-z A-Z 0-9 _ -, space
//    -> '_' (the placeholder-like IDs lsCustomIdCheck also refuses are left to the save's message).
//  - the ★ order (moveControls): a position select (class mvpos) posts rfmoveto=<ID>:<position> at once; that and the up / down
//    buttons (data-back) bring the page back to their row after the reload, not to the top.
//  - the value list (vals_table.h): after a save the page returns to the row whose history tick was changed last (vhBack, called by
//    valsTable; the row's reference waits in sessionStorage over the reload).
//  - WeeWX "only columns in use" (checkbox wxused, GitHub #33): hides the mapping rows without a value (a new free column: + Add column;
//    its unrevealed slots (class fr) are left alone, so a row revealed while the switch is on shows).
//    Class wxhide, not hidden (data-dep owns that). A view only, nothing saved; ticking it again after an edit updates the list.
// The functions between the PURE markers need no DOM (test/form_ui.test.js).
static const char FORM_UI_JS[] = R"JS(
// PURE-BEGIN
function keyFilter(s,max){var o='',bad=false,i,c;s=String(s);for(i=0;i<s.length;i++){c=s.charAt(i).toLowerCase();if(c===' '||c==='-')c='_';
if(!/^[a-z0-9_]$/.test(c)||(!o&&!/[a-z]/.test(c))||(c==='_'&&o.charAt(o.length-1)==='_')){bad=true;continue;}
if(o.length>=max)break;o+=c;}return{v:o,bad:bad};}
function idFilter(s,max){var o='',bad=false,i,c;s=String(s);for(i=0;i<s.length;i++){c=s.charAt(i);if(c===' ')c='_';
if(!/^[A-Za-z0-9_-]$/.test(c)){bad=true;continue;}if(o.length>=max)break;o+=c;}return{v:o,bad:bad};}
// rows: [{used: it has a value (a free row: a name or a value)}] -> hidden per row
function wxUsedHidden(rows,on){return rows.map(function(r){return on&&!r.used;});}
// PURE-END
(function(){var d=document;function isKey(t){return t&&t.classList&&(t.classList.contains('cvk')||t.classList.contains('cgid'));}
function hint(t){var h=t.parentNode.querySelector('.keyh');if(!h){h=d.createElement('small');h.className='keyh';h.style.cssText='display:block;color:#c0392b';h.textContent=(t.classList.contains('cgid')?window.IDH:window.KEYH)||'';t.parentNode.insertBefore(h,t.nextSibling);}
h.hidden=false;clearTimeout(h.tm);h.tm=setTimeout(function(){h.hidden=true;},3000);}
d.addEventListener('input',function(e){var t=e.target;if(!isKey(t))return;var g=t.classList.contains('cgid')?idFilter:keyFilter,m=+t.getAttribute('maxlength')||23,p=t.selectionStart,r=g(t.value,m);
if(r.v!==t.value){var q=g(t.value.slice(0,p),m).v.length;t.value=r.v;try{t.setSelectionRange(q,q);}catch(x){}}if(r.bad)hint(t);},true);
d.addEventListener('change',function(e){var t=e.target;if(isKey(t)&&t.classList.contains('cvk')&&/_$/.test(t.value))t.value=t.value.replace(/_+$/,'');},true);})();
(function(){var d=document;function keep(t){var r=t.getAttribute('data-back');if(r)try{sessionStorage.setItem('backrow',r);}catch(e){}}
d.addEventListener('click',function(e){var t=e.target.closest&&e.target.closest('button[data-back]');if(t)keep(t);},true);
d.addEventListener('change',function(e){var t=e.target;if(!t.classList||!t.classList.contains('mvpos')||!t.form)return;keep(t);
var h=d.createElement('input');h.type='hidden';h.name='rfmoveto';h.value=t.getAttribute('data-id')+':'+t.value;t.form.appendChild(h);
if(t.form.requestSubmit)t.form.requestSubmit();else t.form.submit();});
window.addEventListener('load',function(){var r=null;try{r=sessionStorage.getItem('backrow');sessionStorage.removeItem('backrow');}catch(e){}
var x=r&&d.getElementById(r);if(x)setTimeout(function(){x.scrollIntoView({block:'center'});},50);});})();   // after the save banner's own scroll
function vhBack(B){var F=document.getElementById('sform');if(F)F.addEventListener('submit',function(){var r=B.getAttribute('data-last');if(r)try{sessionStorage.setItem('vhrow',r);}catch(e){}});
var r=null;try{r=sessionStorage.getItem('vhrow');sessionStorage.removeItem('vhrow');}catch(e){}if(!r)return;
B.querySelectorAll('.vr').forEach(function(x){if(x.getAttribute('data-r')!==r)return;
for(var u=x.parentNode;u&&u!==B;u=u.parentNode)if(u.tagName==='UL'&&u.hidden){var b=u.previousElementSibling&&u.previousElementSibling.querySelector('.tvx');if(b){tvToggle(b,true);b.setAttribute('data-o','1');}}
setTimeout(function(){x.scrollIntoView({block:'center'});},0);});}
(function(){var d=document;d.addEventListener('change',function(e){var c=e.target;if(!c.classList||!c.classList.contains('wxused'))return;
var m=c.closest('details'),els=[],rows=[];if(!m)return;
m.querySelectorAll('label').forEach(function(l){var s=l.querySelector('select');if(s){els.push(l);rows.push({used:!!s.value});}});
m.querySelectorAll('#wxfree tr:not(.fr)').forEach(function(r){var i=r.querySelector('input'),s=r.querySelector('select');if(i&&s){els.push(r);rows.push({used:!!(i.value||s.value)});}});
wxUsedHidden(rows,c.checked).forEach(function(h,k){els[k].classList.toggle('wxhide',h);});});})();
)JS";
