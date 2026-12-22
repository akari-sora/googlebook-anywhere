# text to SVG path data at exact font axes; used by hero.py and diagram.py
import os
from functools import lru_cache
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.boundsPen import BoundsPen
FD=os.environ.get('SHOWCASE_FONTS',os.path.expanduser('~/.cache/googlebook-showcase/fonts'))+'/'  # filled by fonts.sh
@lru_cache(None)
def font(name,axes):
    return instantiateVariableFont(TTFont(FD+name+'.ttf'),dict(axes))
def glyph(f,ch):
    n=f.getBestCmap().get(ord(ch))
    return n
def measure(text,name,size,**ax):
    f=font(name,tuple(sorted(ax.items()))); k=size/f['head'].unitsPerEm
    return sum(f['hmtx'][glyph(f,c)][0] for c in text)*k
def has(text,name,**ax):
    f=font(name,tuple(sorted(ax.items()))); return all(glyph(f,c) for c in text)
def path(text,name,size,x,y,track=0,**ax):
    """left-aligned at x, baseline y; returns (d, end x)"""
    f=font(name,tuple(sorted(ax.items()))); gs=f.getGlyphSet(); k=size/f['head'].unitsPerEm; out=[]
    for c in text:
        n=glyph(f,c); pen=SVGPathPen(gs,ntos=lambda v:('%.1f'%v).rstrip('0').rstrip('.')); gs[n].draw(TransformPen(pen,(k,0,0,-k,x,y))); d=pen.getCommands()
        if d: out.append(d)
        x+=f['hmtx'][n][0]*k+track
    return ''.join(out),x
def ink(ch,name,size,**ax):
    f=font(name,tuple(sorted(ax.items()))); gs=f.getGlyphSet(); b=BoundsPen(gs); gs[glyph(f,ch)].draw(b); k=size/f['head'].unitsPerEm
    return tuple(v*k for v in b.bounds)
