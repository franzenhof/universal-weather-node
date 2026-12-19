#pragma once
// The dashboard editor of the settings page (Outputs -> Display -> Dashboard; step 4c-2, K25): the page script as one string.
// Everything between PURE-BEGIN and PURE-END is plain functions without the DOM; test/dash_editor.test.js runs them in Node.
// The data comes from the page: VALS / SENS / QU / QN (settings page, values data), DASHC (the stored charts), the texts in L.
// Charts are kept in a list in the script; the form gets the hidden fields dhcards (the cards, dashCardsOut), dhn, dh<i>t / g / c<j> / k<j> when it is sent.
static const char DASH_EDITOR_JS[] = R"JS(
// PURE-BEGIN
var DPAL=['#3b82f6','#22c55e','#f59e0b','#ef4444','#a855f7','#14b8a6'];
function dashNextColor(used){for(var i=0;i<DPAL.length;i++)if(used.indexOf(DPAL[i])<0)return DPAL[i];return DPAL[used.length%DPAL.length];}
function dashUnitsOf(units){var seen=[],axis=units.map(function(u){var i=seen.indexOf(u);if(i<0){seen.push(u);i=seen.length-1;}return i;});return{axis:axis,units:seen,n:seen.length};}
function dashAutoTitle(curves,QN){if(!curves.length)return'';var q=curves[0].q;
if(q!=='number'&&QN[q]&&curves.every(function(c){return c.q===q;}))return QN[q];
return curves.map(function(c){return c.name;}).join(' · ');}
function dashTitleStore(text,P){var s=text.trim().toLowerCase();for(var i=0;i<P.length;i++)if(P[i][1].toLowerCase()===s)return'@'+P[i][0];return text.trim();}
function dashTitleShow(stored,P){if(stored.charAt(0)!=='@')return stored;var m=/^@(\S+)(?: (.*))?$/.exec(stored);if(!m)return'';for(var i=0;i<P.length;i++)if(P[i][0]===m[1])return P[i][1]+(m[2]?' '+m[2]:'');return'';}
function dashTitleOut(c,P){return c.t===c.s&&c.o?c.o:dashTitleStore(c.t,P);}
function dashMove(a,i,d){var j=i+d;if(j<0||j>=a.length)return false;var x=a[i];a[i]=a[j];a[j]=x;return true;}
function dashPreviewUrl(refs){return'/api/history?range=24h&v='+refs.map(encodeURIComponent).join(',');}
function dashHistField(ref){return'vh_'+ref.replace(/^@/,'').replace('.','_');}
function dashViews(VW,kind){return VW.filter(function(w){return w[1]>>kind&1&&'rate avg10m gust10m trend1h trend3h'.split(' ').indexOf(w[0])>=0;});}
function dashRef(x){return x.w?x.r+'.'+x.w:x.r;}
function dashCardsOut(k){return k.map(function(x){return(x[1]?'':'-')+x[0];}).join(',');}
// Light is received (station.lux has a value now) but not recorded: the Sun & UV card then shows the UV index curve (VALS entry: flags 1 history, 64 recordable; [6] = value now)
function dashLuxUnrecorded(V){return V.some(function(v){return v[0]==='station.lux'&&(v[4]&64)&&!(v[4]&1)&&v[6]!==''&&v[6]!=='&ndash;';});}
// "Light / radiation" (@lightChart): offered while station.lux is recordable (flag 64) and in no chart (ch[].cs[].r)
function dashLightOffer(V,ch){return V.some(function(v){return v[0]==='station.lux'&&(v[4]&64);})&&!ch.some(function(c){return c.cs.some(function(x){return x.r==='station.lux';});});}
// PURE-END
function dashEditor(C){
var d=document,E=d.getElementById('dashed'),K=d.getElementById('dashk'),kd=C.K.map(function(x){return[x[0],x[1]];}),L=C.L,V={},G={},ch=[],i;
function el(t,a,c){var e=d.createElement(t),k;for(k in a)e.setAttribute(k,a[k]);if(c)e.textContent=c;return e;}
var VL=C.V.filter(function(v){return v[4]&64;}),VA={};C.V.forEach(function(v){VA[v[0]]=v;});VL.forEach(function(v){V[v[0]]=v;});
var opt='<option value="">'+L.n+'</option>',last=-1;
VL.slice().sort(function(a,b){return a[2]-b[2];}).forEach(function(v){
if(v[2]!==last){if(last>=0)opt+='</optgroup>';last=v[2];opt+='<optgroup label="'+valsEsc(C.S[v[2]][1])+'">';}
opt+='<option value="'+valsEsc(v[0])+'">'+valsEsc(v[1])+' ('+(C.QU[v[3]]||'')+')'+(v[4]&1?'':' '+L.h)+'</option>';});
opt+='</optgroup>';
var VW=typeof VIEWS!=='undefined'?VIEWS:[];
function name(x){var v=VA[x.r];return(v?C.S[v[2]][0]+'.'+v[1]:x.r)+(x.w?'.'+x.w:'');}
function unit(x){var v=VA[x.r];return v?(C.QU[v[3]]||'')+(x.w==='rate'?'/h':''):'';}
function tk(q){var b=d.querySelector(q);if(b&&!b.checked){b.checked=true;b.dispatchEvent(new Event('change',{bubbles:true}));}}
function tick(r){tk('input[type=checkbox][name="'+dashHistField(r)+'"]');}
C.D.forEach(function(c,k){ch.push({o:c[0],s:dashTitleShow(c[0],C.P),t:dashTitleShow(c[0],C.P),g:c[1],cs:c[2].map(function(x){var p=vwSplit(x[0],VA,VW);return{r:p[0],w:p[1],c:x[1]};}),open:false,si:k});});
function curvesOf(c){return c.cs.filter(function(x){return x.r;}).map(function(x){var v=VA[x.r];return{q:v&&x.w!=='rate'?v[3]:'number',name:name(x)};});}
function title(c){return c.t.trim()||dashAutoTitle(curvesOf(c),C.QN);}
function btn(txt,tt,f){var b=el('button',{type:'button','class':'sb',title:tt},txt);b.onclick=function(e){e.stopPropagation();f();};return b;}
function preview(c,box){var refs=c.cs.filter(function(x){return x.r&&!x.w&&V[x.r]&&(V[x.r][4]&1);}).map(function(x){return x.r;});
if(!refs.length){box.textContent=L.p;return;}box.textContent='';var cv=el('canvas',{width:300,height:70,style:'width:100%;max-width:420px;background:var(--bg);border:1px solid var(--border);border-radius:4px'});box.appendChild(cv);
fetch(dashPreviewUrl(refs),{credentials:'same-origin'}).then(function(r){return r.ok?r.json():null;}).then(function(j){if(!j)return;var x=cv.getContext('2d');
(j.values||[]).forEach(function(v){var cs=c.cs.filter(function(y){return y.r===v.ref;})[0],a=v.v||[],lo=1e99,hi=-1e99;
a.forEach(function(y){if(y!==null){lo=Math.min(lo,y);hi=Math.max(hi,y);}});if(lo>hi)return;if(hi==lo){hi+=1;lo-=1;}
x.strokeStyle=cs?cs.c:'#888';x.beginPath();var pen=false;a.forEach(function(y,k){if(y===null){pen=false;return;}var px=k*299/Math.max(1,a.length-1),py=66-(y-lo)*62/(hi-lo);
if(pen)x.lineTo(px,py);else x.moveTo(px,py);pen=true;});x.stroke();});}).catch(function(){});}
function card(c,n){var b=el('div',{'class':'slot dhch'}),h=el('div',{'class':'dhh'}),u=dashUnitsOf(c.cs.filter(function(x){return x.r;}).map(function(x){return unit(x);})),
t=title(c),tt=el('b',{'class':'dht'});if(c.t.trim())tt.textContent=t;else{var it=el('i',{},t||L.a);tt.appendChild(it);}h.appendChild(tt);
var ca=el('span',{'class':'dhchips'}),k=0;
c.cs.forEach(function(x){if(!x.r)return;var s=el('span',{'class':'dhchip'+(u.axis[k]>1?' dhbad':'')});s.appendChild(el('span',{style:'color:'+x.c},'\u25cf '));
s.appendChild(d.createTextNode(name(x)));ca.appendChild(s);k++;});
h.appendChild(ca);
var ax=el('span',{'class':'dim'},u.n?L.l+' '+u.units[0]+(u.n>1?' · '+L.r+' '+u.units[1]:''):'');h.appendChild(ax);
var bt=el('span',{'class':'dhbt'});bt.appendChild(btn('↑',L.u,function(){if(dashMove(ch,n,-1))draw();}));bt.appendChild(btn('↓',L.dn,function(){if(dashMove(ch,n,1))draw();}));
bt.appendChild(btn('×',L.x,function(){ch.splice(n,1);draw();}));h.appendChild(bt);h.onclick=function(){c.open=!c.open;draw();};b.appendChild(h);
if(u.n>2)b.appendChild(el('p',{'class':'note dhbad'},L.u3));
if(!c.open)return b;
var x=el('div',{'class':'dhb'}),ti=el('input',{type:'text',maxlength:31,placeholder:L.a,list:'dashp','data-t':1}),gi=el('input',{type:'text',maxlength:23,placeholder:L.g});
ti.value=c.t;gi.value=c.g;ti.oninput=function(){c.t=ti.value;};gi.oninput=function(){c.g=gi.value;};
ti.onchange=function(){draw();};
x.appendChild(ti);x.appendChild(gi);
c.cs.forEach(function(y,j){var w=el('div',{'class':'dhc'}),s=el('select',{});s.innerHTML=opt+(y.r&&!V[y.r]?'<option value="'+valsEsc(y.r)+'">'+valsEsc(name(y))+'</option>':'');s.value=y.r;
s.onchange=function(){y.r=s.value;y.w='';if(y.r&&V[y.r]&&!(V[y.r][4]&1)){tick(y.r);V[y.r][4]|=1;G[y.r]=1;}draw();};
var co=el('input',{type:'color',value:y.c});co.onchange=function(){y.c=co.value;};
w.appendChild(s);var xv=V[y.r],vl=xv&&xv[4]&32768?dashViews(VW,vwKind(xv)):[];
if(vl.length){var vs=el('select',{});vs.appendChild(el('option',{value:''},'-'));vl.forEach(function(q){vs.appendChild(el('option',{value:q[0]},q[3]));});vs.value=y.w||'';
vs.onchange=function(){y.w=vs.value;var q=vl.filter(function(z){return z[0]===y.w;})[0];if(q&&vwNeedsWindow(q,xv[4]&1))tk('input.vwt[data-r="'+y.r+'"]');draw();};w.appendChild(vs);}
w.appendChild(co);w.appendChild(btn('↑',L.u,function(){if(dashMove(c.cs,j,-1))draw();}));w.appendChild(btn('↓',L.dn,function(){if(dashMove(c.cs,j,1))draw();}));
w.appendChild(btn('×',L.x,function(){c.cs.splice(j,1);draw();}));x.appendChild(w);
var v=V[y.r];if(v&&G[y.r])x.appendChild(el('small',{'class':'dim'},L.hn.replace('{0}',v[5])));});
var ad=el('button',{type:'button','class':'addbtn'},L.ac);ad.onclick=function(){if(c.cs.length<6){c.cs.push({r:'',c:dashNextColor(c.cs.map(function(z){return z.c;}))});draw();}};x.appendChild(ad);
var pv=el('div',{'class':'dhp'});x.appendChild(pv);preview(c,pv);
if(c.si>=0){var a=el('a',{href:'/#chart-'+c.si,target:'_blank'},L.s);x.appendChild(a);}
b.appendChild(x);return b;}
function drawK(){K.textContent='';kd.forEach(function(x,n){var w=el('div',{'class':'dhc'}),lb=el('label',{}),cb=el('input',{type:'checkbox'});cb.checked=!!x[1];cb.onchange=function(){x[1]=cb.checked?1:0;};lb.appendChild(cb);lb.appendChild(d.createTextNode(' '+C.KL[x[0]]));w.appendChild(lb);
w.appendChild(btn('↑',L.u,function(){if(dashMove(kd,n,-1))drawK();}));w.appendChild(btn('↓',L.dn,function(){if(dashMove(kd,n,1))drawK();}));K.appendChild(w);});}
function draw(){E.textContent='';ch.forEach(function(c,n){E.appendChild(card(c,n));});}
var dl=el('datalist',{id:'dashp'});C.P.forEach(function(p){dl.appendChild(el('option',{value:p[1]}));});d.body.appendChild(dl);
(function(){var P=C.P.filter(function(p){return p[0]==='lightChart';})[0],b=d.getElementById('dhaddc'),lb=el('button',{type:'button','class':'addbtn'},'+ '+P[1]),dr=draw;
b.parentNode.insertBefore(lb,b.nextSibling);
lb.onclick=function(){var v=V['station.lux'];if(v&&!(v[4]&1)){tick(v[0]);v[4]|=1;G[v[0]]=1;}ch.push({t:P[1],g:'',cs:[{r:'station.lux',c:'#e0b43e'}],open:false,si:-1});draw();};
draw=function(){dr();lb.style.display=dashLightOffer(C.V,ch)&&ch.length<24?'':'none';};})();
d.getElementById('dhaddc').onclick=function(){if(ch.length<24){ch.push({t:'',g:'',cs:[{r:'',c:DPAL[0]}],open:true,si:-1});draw();}};
var f=d.getElementById('sform');f.addEventListener('submit',function(){var old=f.querySelectorAll('.dhf'),n=0;for(i=0;i<old.length;i++)old[i].remove();
function add(k,v){var h=el('input',{type:'hidden',name:k,'class':'dhf'});h.value=v;f.appendChild(h);}
add('dhcards',dashCardsOut(kd));add('dhn',ch.length);ch.forEach(function(c,k){add('dh'+k+'t',dashTitleOut(c,C.P));add('dh'+k+'g',c.g);
c.cs.forEach(function(x,j){add('dh'+k+'c'+j,dashRef(x));if(x.w)add(dashHistField(dashRef(x)),'1');add('dh'+k+'k'+j,x.c);});});});
drawK();draw();
if(dashLuxUnrecorded(C.V)){var lh=d.getElementById('dashluxh');if(lh)lh.textContent=L.lux;}}
)JS";
