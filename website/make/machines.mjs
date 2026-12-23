// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// machines.mjs DEVICES.js OUT.json: the machines of the film (its devices.js) as inline SVG for the page. Each one stands on y = its height,
// and leaves an empty place for the footage, given in per cent of the drawing.
import {readFileSync,writeFileSync} from 'node:fs'; import {dirname,join} from 'node:path';
const [, ,from,to]=process.argv;
const PAL={ink:'#0b1420',panel:'#101d2e',line:'#2b405a',ice:'#d3f5ee',az:'#6fa8ff',mint:'#8fe3dc',mute:'#a3b5c9',white:'#f4fbfa'};
const esc=s=>s.replace(/&/g,'&amp;').replace(/</g,'&lt;'),lerp=(a,b,t)=>a+(b-a)*t,len=(v,o)=>v.length*o.s*.53;
const APP=readFileSync(join(dirname(from),'ways.js'),'utf8').match(/^const APP = .*$/m)[0]; // our mark, for the row of apps on the Mac
const DEVICE=new Function('PAL','esc','lerp','len','uid',APP+readFileSync(from,'utf8')+';return DEVICE')(PAL,esc,lerp,len,0);
const out={};
function put(name,kind,w,h,left,top,W,H,o={}){
  let s=DEVICE[kind]([left,top,w,h],o);
  s=s.replace(/font-family:I;/g,'').replace(/(\.\d*?)0+(?=["\s])/g,(m,a)=>a==='.'?'':a);
  s=s.replace(/<\/text><text [^>]*fill="(#5a6675)"[^>]*>(\/[^<]*)<\/text>/,(m,c,t)=>`<tspan fill="${c}">${t}</tspan></text>`);
  out[name]={svg:`<svg viewBox="0 0 ${W} ${H}" aria-hidden="true">${s}</svg>`,x:left/W*100,y:top/H*100,w:w/W*100,h:h/H*100,W,H};
}
// monitor: footage 1040x585, bars 86*z above, margins 12 + 12, foot 53 below
const z=1.3,bars=86*z; put('monitor','tab',1040,585,24,24+bars,1088,24+bars+585+24+53,{page:'akari-sora.github.io/gbos-web',zoom:z});
// the same monitor with the Mac's own desktop and our app's window: footage 1080x608, 88 beside it, 110 above, the row of apps and the foot below
put('mac','mac',1080,608,88,110,1256,960);
// laptop: 960x600, 16/26 around, keyboard below
{const w=960,h=600,H=26+h+40+5+82+14; put('laptop','pc',w,h,66,26,w+132,H)}
// tablet: 1120x700, 24 around, 4 for the keys
put('tablet','slab',1120,700,24,28,1168,752);
writeFileSync(to,JSON.stringify(out)); for(const k in out) console.log(k,out[k].svg.length,out[k].W,out[k].H,out[k].x.toFixed(2),out[k].y.toFixed(2),out[k].w.toFixed(2),out[k].h.toFixed(2));
