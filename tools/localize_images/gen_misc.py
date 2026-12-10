from common import *
from gen_bat import text_layer, apply_glow
from gen_menu import LOGO
SANSB=FONT_DIR+'NotoSansCJK-Bold.ttc'
SANS=FONT_DIR+'NotoSansCJK-Regular.ttc'
SERIFB=FONT_DIR+'NotoSerifCJK-Bold.ttc'
def logo_variant(mono=False):
    if not mono: return LOGO
    a=np.array(LOGO).astype(float); rgb=a[...,:3]
    g=rgb.max(2,keepdims=True)                     # orange rim -> light grey rim, black glyphs stay black
    return Image.fromarray(np.dstack([np.repeat(g,3,2)*1.0,a[...,3:]]).clip(0,255).astype(np.uint8),'RGBA')
def paste(a, L, cx, bottom, w):
    im=Image.fromarray(a).convert('RGBA'); h=round(L.height*w/L.width)
    im.alpha_composite(L.resize((w,h),Image.LANCZOS),(round(cx-w/2),round(bottom-h)))
    return np.array(im.convert('RGB'))
def box_mask(shape, boxes):
    m=np.zeros(shape[:2],bool)
    for x0,y0,x1,y1 in boxes: m[y0:y1,x0:x1]=True
    return m
def build_developer():
    a=load('developer.bmp')
    c=fsr(a,box_mask(a.shape,[(214,166,428,224),(172,233,470,252)]))
    c=paste(c,logo_variant(True),320,224,206)
    t=text_layer((640,480),[("她的骑士团·荣耀 制作委员会",(320,241),F(SANSB,15),"mm",0)])
    return apply_glow(c,t,fill=(255,255,255),glow=(255,255,255),gain=1.2,radius=1.6,glow_dilate=0,strength=0.5)

def build_cook():
    a=load('cookbmp.bmp'); r=a.astype(int)
    L=r.mean(2); m=np.zeros(L.shape,np.uint8)
    reg=(slice(20,78),slice(10,400))
    sub=a[reg]; Lm=sub.max(2).astype(np.uint8); med=cv2.medianBlur(Lm,21).astype(int)
    m[reg]=((Lm.astype(int)-med>12)&(Lm>90)).astype(np.uint8)*255
    m=cv2.dilate(m,np.ones((7,7),np.uint8))
    c=fsr(a,m>0)
    t=text_layer((640,480),[("公主的特别料理",(24,46),F(SANS,44),'lm',4)])
    return apply_glow(c,t,fill=(252,252,250),glow=(235,240,235),gain=1.0,radius=2.0,glow_dilate=0,strength=0.45)
def build_gameover():
    a=load('gameover.bmp')
    reg=(slice(8,80),slice(12,430))
    sub=a[reg]; Lm=sub.mean(2).astype(np.uint8); med=cv2.medianBlur(Lm,31).astype(int)
    m=np.zeros(a.shape[:2],np.uint8)
    m[reg]=((Lm.astype(int)-med<-14)|(Lm.astype(int)-med>14)).astype(np.uint8)*255
    m=cv2.dilate(m,np.ones((7,7),np.uint8))
    c=fsr(a,m>0)
    t=text_layer((640,480),[("游戏结束",(28,44),F(SERIFB,60),'lm',22)])
    # original lettering: flat warm brown with a soft pale halo
    return apply_glow(c,t,fill=(109,95,66),glow=(240,236,214),gain=1.4,radius=2.2,glow_dilate=1,strength=0.55)

def build_teamsng():
    a=load('TEAMSNG.BMP')
    a=cv2.inpaint(a,box_mask(a.shape,[(336,192,442,226)]).astype(np.uint8)*255,6,cv2.INPAINT_TELEA)
    t=text_layer((640,480),[("星与少女",(340,210),F(SANS,21),'lm',1)])
    return apply_glow(a,t,fill=(245,245,243),glow=(255,255,196),gain=1.1,radius=2.6,glow_dilate=1,strength=0.5)
def build_sword():
    a=load('SWORD.JPG')
    x0,y0,x1,y1=470,860,800,1000
    r=a[y0:y1,x0:x1].astype(int); R,G,B=r[...,0],r[...,1],r[...,2]
    m=np.zeros(a.shape[:2],np.uint8)
    m[y0:y1,x0:x1]=(((R>140)&(R-B>60))|((R-G>40)&(R>90))).astype(np.uint8)*255
    m=cv2.dilate(m,np.ones((3,3),np.uint8))
    c=fsr(a,m>0)
    return paste(c,LOGO,640,985,300)

