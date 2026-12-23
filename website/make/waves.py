# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# waves.py OUT.svg: the bundle of lines that runs along the wall, the same kind of curve as the wallpaper of the system.
import math,sys
W,H,N=2400,760,26
def y(i,x):
    t=i/(N-1); u=x/W
    mid=H*(.60+.13*math.sin(u*math.pi*2.2+.4)-.16*u)
    turn=math.sin(u*math.pi*2.55+.35)                       # where it is 0 the ribbon shows its edge
    wide=H*(.10+.27*(1-math.cos(u*math.pi*1.9+.5))/2)
    return mid+(t-.5)*2*wide*turn+H*.05*math.sin(u*math.pi*4.1+t*2.6)
def d(i):
    p=[(x,y(i,x)) for x in range(-40,W+81,40)]; s='M%.0f %.1f'%p[0]
    for a,b in zip(p[1:],p[2:]): s+='Q%.0f %.1f %.0f %.1f'%(a[0],a[1],(a[0]+b[0])/2,(a[1]+b[1])/2)
    return s
o=[f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" preserveAspectRatio="xMidYMid slice" fill="none">',
'<defs><linearGradient id="g" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="%d" y2="0"><stop offset="0" stop-color="#2f55b8"/><stop offset=".3" stop-color="#6fa8ff"/><stop offset=".52" stop-color="#8fe3dc"/><stop offset=".74" stop-color="#6fa8ff"/><stop offset="1" stop-color="#3f6fd1"/></linearGradient></defs><g stroke="url(#g)">'%W]
for i in range(N):
    t=i/(N-1); o.append(f'<path d="{d(i)}" stroke-width="{1.1+1.9*math.sin(t*math.pi)**2:.2f}" opacity="{.16+.62*math.sin(t*math.pi*1.0)**1.4:.2f}"/>')
open(sys.argv[1],'w').write(''.join(o)+'</g></svg>\n'); print(len(''.join(o)))
