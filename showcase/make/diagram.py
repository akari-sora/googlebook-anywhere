# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# diagram.py OUTDIR: draws how-it-works.svg in every language of the front page. Text becomes outlines, so it looks the same
# everywhere. Run: uv run --no-project --with fonttools python diagram.py ../
import os,re,sys
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from glyphs import path,measure,has
INK,PANEL,LINE,ICE,AZ,MUTE,WHITE='#0b1420','#101d2e','#2b405a','#d3f5ee','#8db9ff','#a3b5c9','#f4fbfa'
W,X0,LAB,GAP,COLS=1180,36,176,14,3
CW=(W-2*X0-LAB-GAP*COLS)/COLS; colx=[X0+LAB+GAP+i*(CW+GAP) for i in range(COLS)]
T={
'en':(None,'How the three modules are put together',
 [('PC','released'),('Browser','new'),('Tablet','in development')],
 [("Google's official image, which you download",[("x86-64 edition: kernel, system and apps",1),("arm64 edition: system and apps",2)]),
  ('This project',[('Image builder: a vendor partition for your model, boot menu, your own signing key',1),('Page and boot image: read your file, start Android, keep the running machine for the next visit',1),("App: starts the image's programs as ordinary processes and draws their screen in its window",1)]),
  ('Other open source',[('systemd-boot; Mesa for the AMD profile',1),('unkernel: Linux and an arm64 processor in WebAssembly; virglrenderer; a LineageOS vendor partition',1),('Turnip, the Mesa driver for the graphics chip',1)]),
  ('Already there',[('A computer with UEFI firmware',1),('Chrome with WebAssembly and WebGL\u00a02',1),("The tablet's own Android and kernel, unchanged",1)])]),
'zh-TW':('tc','三個模組的組成',
 [('電腦','已發布'),('瀏覽器','新增'),('平板','開發中')],
 [('Google 官方映像\n由你下載',[('x86-64 版：核心、系統與應用程式',1),('arm64 版：系統與應用程式',2)]),
  ('本專案',[('映像建置工具：配合機型的 vendor 分割區、開機選單、你自己的簽章金鑰',1),('網頁與開機映像：讀取你的檔案、啟動 Android，並保存執行中的系統供下次使用',1),('App：把映像裡的程式當成一般行程啟動，畫面顯示在自己的視窗裡',1)]),
  ('其他開源專案',[('systemd-boot；AMD 機型設定另外使用 Mesa',1),('unkernel：以 WebAssembly 執行的 Linux 與 arm64 處理器；virglrenderer；LineageOS 的 vendor 分割區',1),('Turnip：Mesa 的繪圖晶片驅動程式',1)]),
  ('原本就有的',[('使用 UEFI 韌體的電腦',1),('支援 WebAssembly 與 WebGL\u00a02 的 Chrome',1),('平板原本的 Android 與核心，不做修改',1)])]),
'zh-CN':('sc','三个模块的组成',
 [('电脑','已发布'),('浏览器','新增'),('平板','开发中')],
 [('Google 官方镜像\n由你下载',[('x86-64 版：内核、系统与应用',1),('arm64 版：系统与应用',2)]),
  ('本项目',[('镜像构建工具：适配机型的 vendor 分区、启动菜单、你自己的签名密钥',1),('网页与启动镜像：读取你的文件、启动 Android，并保存运行中的系统供下次使用',1),('App：把镜像里的程序作为普通进程启动，画面显示在自己的窗口里',1)]),
  ('其他开源项目',[('systemd-boot；AMD 机型配置另外使用 Mesa',1),('unkernel：用 WebAssembly 运行的 Linux 与 arm64 处理器；virglrenderer；LineageOS 的 vendor 分区',1),('Turnip：Mesa 的\n图形芯片驱动',1)]),
  ('原本就有的',[('使用 UEFI 固件的电脑',1),('支持 WebAssembly 与 WebGL\u00a02 的 Chrome',1),('平板原有的 Android 与内核，不做修改',1)])]),
'ja':('jp','三つのモジュールの構成',
 [('PC','公開済み'),('ブラウザー','新規追加'),('タブレット','開発中')],
 [('Google の公式\nイメージ（自分で\nダウンロード）',[('x86-64 版：カーネル、システム、アプリ',1),('arm64 版：システムとアプリ',2)]),
  ('このプロジェクト',[('イメージ作成ツール：機種に\n合わせた vendor 領域、\n起動メニュー、自分の署名鍵',1),('ページと起動イメージ：\nファイルを読み、Android を\n起動し、動作中の状態を保存',1),('アプリ：イメージ内の\nプログラムを普通のプロセスで\n起動し、ウィンドウに表示',1)]),
  ('ほかの\nオープンソース',[('systemd-boot、AMD 用の\nプロファイルでは Mesa も使用',1),('unkernel：WebAssembly で\n動く Linux と arm64 CPU。\nvirglrenderer、LineageOS の\nvendor パーティション',1),('Turnip：GPU 用の Mesa\nドライバー',1)]),
  ('もともとあるもの',[('UEFI ファームウェアの PC',1),('WebAssembly と WebGL\u00a02 に対応した Chrome',1),('タブレット本来の Android とカーネル（変更なし）',1)])]),
}
def runs(t,cjk):
    out=[]
    for c in t:
        f='instrument' if has(c,'instrument',wdth=100,wght=500) and not (cjk and c in '“”‘’…—') else cjk
        if out and out[-1][0]==f: out[-1][1]+=c
        else: out.append([f,c])
    return out
def ax(f,w): return dict(wdth=100,wght=w) if f=='instrument' else dict(wght=w)
def width(t,size,w,cjk): return sum(measure(s,f,size,**ax(f,w)) for f,s in runs(t,cjk))
GL={} # every glyph is drawn once and used by its id
def draw(t,size,x,y,w,cjk):
    d=''
    for f,s in runs(t,cjk):
        for c in s:
            k=(f,size,w,c)
            if k not in GL: GL[k]=('g%x'%len(GL),path(c,f,size,0,0,**ax(f,w))[0])
            if GL[k][1]: d+=f'<use href="#{GL[k][0]}" x="{x:.1f}" y="{y:.1f}"/>'
            x+=measure(c,f,size,**ax(f,w))
    return d
NOSTART='、。，；：）」』！？ーッャュョっゃゅょ々'
def wrap(t,size,w,mx,cjk):
    """break at spaces, between CJK characters and between whole katakana words; never leave a mark at the start of a line"""
    if '\n' in t: return t.split('\n')
    toks=re.findall(r'[A-Za-z0-9.+\-\'’]+[,;:.]?|[ァ-ヶー]+|\s+|.',t) if cjk else re.findall(r'[^ ]+| +',t)
    lines,cur=[],''
    for k in toks:
        if width((cur+k).rstrip(),size,w,cjk)<=mx or not cur or k in NOSTART: cur+=k
        else: lines.append(cur.strip()); cur=k.lstrip()
    if cur.strip(): lines.append(cur.strip())
    if len(lines)>1 and cjk and width(lines[-1],size,w,cjk)<size*2.6: # no single characters on the last line
        return wrap(t,size,w,mx-size*0.8,cjk)
    return lines
def icon(i,x,y): # the three screens of the banner
    s=f'fill="{PANEL}" stroke="{AZ}" stroke-width="2.5"'
    if i==0: return f'<rect x="{x+3}" y="{y}" width="32" height="21" rx="2.5" {s}/><path d="M{x-1} {y+25}h40" stroke="{AZ}" stroke-width="3.5" stroke-linecap="round"/>'
    if i==1: return f'<rect x="{x+1}" y="{y}" width="34" height="26" rx="3" {s}/><path d="M{x+1} {y+8}h34" stroke="{AZ}" stroke-width="2.5"/><circle cx="{x+6}" cy="{y+4}" r="1.3" fill="{AZ}"/>'
    return f'<rect x="{x+1}" y="{y-1}" width="22" height="28" rx="4" {s}/>'
def build(lang):
    GL.clear(); cjk,title,heads,rows=T[lang]; TS,LS=(20,18) if cjk is None else (19,17); lh=round(TS*1.42); o=[]; y=40
    for i,(n,s) in enumerate(heads):
        x=colx[i]; o.append(icon(i,x,y-3)); o.append(f'<g fill="{WHITE}">'+draw(n,27,x+50-[0,4,10][i],y+20,650,cjk)+'</g>')
        o.append(f'<g fill="{MUTE}">{draw(s,17,x+62-[0,4,10][i]+width(n,27,650,cjk),y+20,450,cjk)}</g>')
    y+=48
    style=[(ICE,None,INK,550),(AZ,None,INK,550),(PANEL,LINE,'#e2edf5',480),('none',LINE,MUTE,480)]
    for r,(lab,cells) in enumerate(rows):
        fill,line,col,wt=style[r]; pos=0; laid=[]
        for t,span in cells:
            w=CW*span+GAP*(span-1); laid.append((colx[pos],w,wrap(t,TS,wt,w-36,cjk))); pos+=span
        ll=wrap(lab,LS,600,LAB-8,cjk); n=max(len(l) for *_,l in laid); h=max(n*lh+30,len(ll)*round(LS*1.36)+24)
        for x,w,lines in laid:
            for l in lines: assert width(l.rstrip('、。，；：'),TS,wt,cjk)<=w-28,f'{lang}: too wide for its box: {l}' # a closing mark may hang
            o.append(f'<rect x="{x:.1f}" y="{y}" width="{w:.1f}" height="{h}" rx="7" fill="{fill}"'+(f' stroke="{line}" stroke-width="1.6"'+(' stroke-dasharray="5 5"' if fill=='none' else '') if line else '')+'/>')
            ty=y+(h-len(lines)*lh)/2+TS*1.06
            o.append(f'<g fill="{col}">'+''.join(draw(l,TS,x+18,ty+k*lh,wt,cjk) for k,l in enumerate(lines))+'</g>')
        lh2=round(LS*1.36); ty=y+(h-len(ll)*lh2)/2+LS*1.02
        o.append(f'<g fill="{MUTE if r>1 else [ICE,AZ][r]}">'+''.join(draw(l,LS,X0,ty+k*lh2,600,cjk) for k,l in enumerate(ll))+'</g>')
        y+=h+10
    H=y+26
    desc='; '.join(f"{heads[c][0]}: "+' / '.join((cells[c] if len(cells)==3 else cells[min(c,1)])[0] for _,cells in rows) for c in range(3))
    desc=desc.replace('\n',''); esc=lambda t:t.replace('&','&amp;').replace('<','&lt;')
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" role="img" aria-labelledby="t d"><title id="t">{esc(title)}</title><desc id="d">{esc(desc)}</desc><rect x=".5" y=".5" width="{W-1}" height="{H-1}" rx="18" fill="{INK}" stroke="#22344a"/><defs>'+''.join(f'<path id="{i}" d="{d}"/>' for i,d in GL.values() if d)+'</defs>'+''.join(o)+'</svg>\n'
if __name__=='__main__':
    for lang in T:
        s=build(lang); f=os.path.join(sys.argv[1],'how-it-works'+('' if lang=='en' else '.'+lang)+'.svg'); open(f,'w').write(s); print(f,len(s))
