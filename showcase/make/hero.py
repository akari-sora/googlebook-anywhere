import math,sys,os
sys.path.insert(0,os.path.dirname(__file__))
from glyphs import path,ink,font
W,H=1280,396
INK,PANEL,LINE,ICE,AZ,MUTE='#0b1420','#101d2e','#2b405a','#d3f5ee','#6fa8ff','#8ea3ba'
top,h=122,204; base=top+152; size=174
frames=[('pc',50,588),('tab',670,346),('slab',1050,180)]
def wave(i,n,x):
    t=i/(n-1); u=x/W
    a=math.sin(u*math.pi*2.05+0.55+t*1.15); b=math.sin(u*math.pi*0.9+0.2)
    return top+h*0.60+ (t-0.5)*h*(0.25+0.95*b*b) + a*h*(0.30-0.20*t)
def curve(i,n):
    pts=[(x,wave(i,n,x)) for x in range(20,W-10,20)]
    d='M%.0f %.1f'%pts[0]
    for k in range(1,len(pts)-1):
        mx,my=(pts[k][0]+pts[k+1][0])/2,(pts[k][1]+pts[k+1][1])/2
        d+='Q%.0f %.1f %.0f %.1f'%(pts[k][0],pts[k][1],mx,my)
    return d
def fit(word,x,w,pad,weight=780):
    """each letter gets the width axis that makes the word fill its screen"""
    lo,hi=50,150
    def total(v):
        f=font('anybody',(('wdth',v),('wght',weight))); k=size/2000; cm=f.getBestCmap()
        return sum(f['hmtx'][cm[ord(c)]][0] for c in word)*k
    for _ in range(9):
        m=round((lo+hi)/2,1)
        if total(m)>w-2*pad: hi=m
        else: lo=m
    v=lo; s=(w-total(v))/2
    d,_=path(word,'anybody',size,x+s,base,wdth=v,wght=weight); print(word,v,round(total(v)),w,file=sys.stderr); return d
o=[f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" role="img" aria-label="Googlebook Anywhere"><title>Googlebook Anywhere</title>']
o.append(f'<defs><linearGradient id="w" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#3f6fd1"/><stop offset=".45" stop-color="#8fe3dc"/><stop offset=".7" stop-color="#6fa8ff"/><stop offset="1" stop-color="#8fe3dc"/></linearGradient><clipPath id="s">')
for k,x,w in frames: o.append(f'<rect x="{x}" y="{top}" width="{w}" height="{h}" rx="{ {"pc":10,"tab":10,"slab":16}[k] }"/>')
o.append('</clipPath></defs>')
o.append(f'<rect x=".5" y=".5" width="{W-1}" height="{H-1}" rx="18" fill="{INK}" stroke="#22344a"/>')
d,_=path('Googlebook','anybody',58,46,86,wdth=112,wght=520); o.append(f'<path fill="{ICE}" d="{d}"/>')
# screens
for k,x,w in frames: o.append(f'<rect x="{x}" y="{top}" width="{w}" height="{h}" rx="{ {"pc":10,"tab":10,"slab":16}[k] }" fill="{PANEL}"/>')
n=15; o.append('<g clip-path="url(#s)" fill="none" stroke="url(#w)" stroke-width="1.6">')
for i in range(n): o.append(f'<path opacity="{0.28+0.42*math.sin(math.pi*(i+.5)/n):.2f}" d="{curve(i,n)}"/>')
o.append('</g>')
words=('Any','whe','re'); pads=(18,12,10)
for (k,x,w),t,p in zip(frames,words,pads): o.append(f'<path fill="#f4fbfa" d="{fit(t,x,w,p)}"/>')
# the parts that say which screen it is
x,w=frames[0][1:]; b=top+h
o.append(f'<rect x="{x}" y="{top}" width="{w}" height="{h}" rx="10" fill="none" stroke="{LINE}" stroke-width="5"/>')
o.append(f'<path fill="#22344a" d="M{x-16} {b+11}h{w+32}l-14 16q-3 4 -9 4h{-(w-14)}q-6 0 -9 -4z"/><rect x="{x+w/2-46:.0f}" y="{b+11}" width="92" height="6" rx="3" fill="{INK}"/>')
x,w=frames[1][1:]
o.append(f'<path fill="{LINE}" d="M{x} {top+26}v-14a12 12 0 0 1 12-12h{w-24}a12 12 0 0 1 12 12v14z" transform="translate(0,-28)"/><path fill="{PANEL}" d="M{x+62} {top-2}v-14q0-6 6-6h96q6 0 6 6v14z"/>')
o+= [f'<circle cx="{x+16+i*14}" cy="{top-14}" r="3.6" fill="{c}"/>' for i,c in enumerate((AZ,'#8fe3dc',MUTE))]
o.append(f'<path fill="none" stroke="{LINE}" stroke-width="5" d="M{x} {top-3}V{b-8}q0 8 8 8h{w-16}q8 0 8 -8V{top-3}"/>')
x,w=frames[2][1:]
o.append(f'<rect x="{x-5}" y="{top-5}" width="{w+10}" height="{h+10}" rx="20" fill="none" stroke="{LINE}" stroke-width="11"/><circle cx="{x+w/2}" cy="{top-5}" r="2.6" fill="{MUTE}"/>')
o.append('</svg>'); open(sys.argv[1],'w').write(''.join(o)); print(len(''.join(o)),file=sys.stderr)
