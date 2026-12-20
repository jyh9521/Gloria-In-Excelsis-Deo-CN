from common import *
A=ASSETS
SERIFB=FONT_DIR+'NotoSerifCJK-Bold.ttc'
SANSB=FONT_DIR+'NotoSansCJK-Bold.ttc'
def text_layer(size, items, shear=0.0):
    """items: list of (text, (x,y), font, anchor, tracking). Returns float mask 0..1."""
    W,H=size
    m=Image.new('L',(W,H),0); d=ImageDraw.Draw(m)
    for text,(x,y),font,anchor,tracking in items:
        if tracking:
            asc,desc=font.getmetrics()   # per-glyph drawing must share one baseline
            yb={'t':y+asc,'m':y+(asc-desc)/2,'s':y}[anchor[1]]
            tw=sum(font.getlength(ch) for ch in text)+tracking*(len(text)-1)
            x={'l':x,'m':x-tw/2,'r':x-tw}[anchor[0]]
            for ch in text:
                d.text((x,yb),ch,font=font,fill=255,anchor='ls'); x+=d.textlength(ch,font=font)+tracking
        else:
            d.text((x,y),text,font=font,fill=255,anchor=anchor)
        if shear:
            m=m.transform(m.size,Image.AFFINE,(1,shear,-shear*y,0,1,0),resample=Image.BICUBIC); d=ImageDraw.Draw(m)
    return np.array(m).astype(float)/255
def apply_glow(canvas, t, fill=(250,250,245), glow=(255,255,196), gain=1.6, radius=2.2, glow_dilate=1, strength=0.55, edge=None, edge_alpha=0.6):
    g=cv2.dilate(t,np.ones((2*glow_dilate+1,)*2)) if glow_dilate else t
    g=(cv2.GaussianBlur(g,(0,0),radius)*gain).clip(0,1)[...,None]; t=t[...,None]
    c=canvas.astype(float)
    c=c*(1-g*strength)+np.array(glow,float)*g*strength
    if edge is not None:
        e=(cv2.GaussianBlur(cv2.dilate(t[...,0],np.ones((2,2))),(0,0),0.5)[...,None]*edge_alpha).clip(0,1)
        c=c*(1-e)+np.array(edge,float)*e
    c=c*(1-t)+np.array(fill,float)*t
    return c.clip(0,255).astype(np.uint8)
def glow_text(canvas, text, xy, font, fill=(250,250,245), glow=(255,255,196), gain=1.6, radius=2.2, shear=0.0, anchor='lm', glow_dilate=1, tracking=0):
    H,W=canvas.shape[:2]
    t=text_layer((W,H),[(text,xy,font,anchor,tracking)],shear)
    return apply_glow(canvas,t,fill,glow,gain,radius,glow_dilate)
def build_bat(fontpath=SERIFB, size=34, shear=0.22):
    a=load('batlmenu.bmp')
    out=a.copy()
    out[0:420,0:384]=0
    bar=np.zeros((45,192,3),np.uint8); bar[18:45]=a[423:450,192:384]   # empty highlighted row (bar only)
    f=ImageFont.truetype(fontpath,size)
    cmds=["查看","移动","攻击","剑技","防御","魔法","特技","道具","选项"]
    for i,t in enumerate(cmds):
        y=i*45
        out[y:y+45,192:384]=bar
        for x0 in (0,192):
            out=glow_text(out,t,(x0+10,y+22),f,shear=shear,anchor='lm')
    # End Turn block (active / dim) and stance labels
    out[0:108,384:600]=0
    fe=ImageFont.truetype(fontpath,32)
    out=glow_text(out,"结束回合",(392,27),fe,shear=shear)
    out=glow_text(out,"结束回合",(392,82),fe,fill=(60,60,52),glow=(200,200,160),gain=1.4,shear=shear)
    out[120:270,384:434]=0
    fs=ImageFont.truetype(SANSB,19)
    for t,y in (("牵制",137),("反击",192),("防御",248)):
        out=glow_text(out,t,(388,y),fs,radius=1.6,gain=1.2,glow_dilate=0)
    return out

