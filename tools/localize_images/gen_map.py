from common import *
SERIF=FONT_DIR+'NotoSerifCJK-Bold.ttc'
SERIFR=FONT_DIR+'NotoSerifCJK-Regular.ttc'
# (bbox of original label, chinese, font size, vertical?)
LABELS=[
 ((178,0,442,60),  '艾斯纳德大陆',36,False,'title'),
 ((513,6,588,60),  '盖达洋',20,False,'b'),
 ((506,71,550,93), '安西德',17,False,'b'),
 ((426,81,472,96), '戈达拉斯',11,False,'s'),
 ((203,81,264,122),'盖达拉角',15,False,'b'),
 ((310,94,362,116),'帕罗拉',17,False,'b'),
 ((128,121,195,144),'梅尔罗安',17,False,'b'),
 ((378,148,442,168),'梅迪瓦尔德',17,False,'b'),
 ((187,166,207,179),'奥利斯',11,False,'s'),
 ((240,172,290,196),'拜兰',17,False,'b'),
 ((392,178,423,190),'拉卡尔',11,False,'s'),
 ((515,187,541,200),'埃希林',11,False,'s'),
 ((430,206,487,229),'马蒂拉德',17,False,'b'),
 ((215,211,244,225),'伊麦',11,False,'s'),
 ((12,203,82,264), '埃斯达洋',20,False,'b'),
 ((178,232,201,243),'奥金',11,False,'s'),
 ((259,246,292,261),'瓦雷',11,False,'s'),
 ((294,246,327,261),'卡弗',11,False,'s'),
 ((112,268,148,281),'阿里蒙',11,False,'s'),
 ((165,262,198,287),'泽德',17,False,'b'),
 ((228,337,263,348),'罗利隆',11,False,'s'),
 ((423,277,494,298),'卡米利昂',17,False,'b'),
 ((379,307,414,328),'艾亚斯',17,False,'b'),
 ((462,340,496,352),'德尔福斯',11,False,'s'),
 ((380,409,423,423),'卡利托',11,False,'s'),
 ((184,422,314,452),'泽达洋',20,False,'b'),
 ((527,268,564,362),'埃哈山',17,True,'b'),
 ((298,205,346,346),'德萨奇山',17,True,'b',(318,264,346,346)),
]
def label_mask(a, box):
    x0,y0,x1,y1=box
    L=a.astype(float).mean(2).astype(np.uint8)
    pad=12
    X0,Y0,X1,Y1=max(0,x0-pad),max(0,y0-pad),min(640,x1+pad),min(480,y1+pad)
    sub=L[Y0:Y1,X0:X1]; med=cv2.medianBlur(sub,15).astype(float)
    d=sub.astype(float)-med
    m=np.zeros(L.shape,np.uint8)
    mm=((d<-5)|((d>7)&(sub<200))).astype(np.uint8)   # skip the bright magic-circle sparkles
    m[Y0:Y1,X0:X1]=mm
    box_m=np.zeros(L.shape,np.uint8); box_m[y0:y1,x0:x1]=1
    m&=box_m
    return cv2.dilate(m*255,np.ones((3,3),np.uint8))
def engrave(a, items):
    H,W=a.shape[:2]
    t=np.zeros((H,W)); 
    for text,box,size,vert,kind in items:
        f=F(SERIF if kind!='s' else SERIFR,size)
        m=Image.new('L',(W,H),0); d=ImageDraw.Draw(m)
        x0,y0,x1,y1=box; cx=(x0+x1)/2; cy=(y0+y1)/2
        if vert:
            n=len(text); step=size*1.05; top=cy-step*n/2+step/2
            for i,ch in enumerate(text): d.text((cx,top+i*step),ch,font=f,fill=255,anchor='mm')
        else:
            tr=size*0.12 if kind!='s' else 0
            w=sum(f.getlength(ch) for ch in text)+tr*(len(text)-1)
            x=cx-w/2; yb=cy+ (f.getbbox('国')[3]+f.getbbox('国')[1])/2*0  # centred below
            for ch in text:
                d.text((x,cy),ch,font=f,fill=255,anchor='lm'); x+=f.getlength(ch)+tr
        t=np.maximum(t,np.array(m).astype(float)/255)
    c=a.astype(float)
    # engraved look of the original labels: darker core, faint light rim at lower-right
    hi=np.roll(np.roll(t,1,0),1,1); hi=np.clip(hi-t,0,1)
    c=c*(1-0.24*t[...,None])
    c=c+ (255-c)*0.22*hi[...,None]
    return c.clip(0,255).astype(np.uint8)
def build_map(best=True):
    a=load('neto6.bmp')
    m=np.zeros(a.shape[:2],np.uint8)
    for box,*_ in LABELS: m|=label_mask(a,box)
    clean=fsr(a,m>0,best)
    n6=engrave(clean,[(L[1],L[5] if len(L)>5 else L[0],L[2],L[3],L[4]) for L in LABELS])
    # neto1 = neto6 + the magic circle glow (difference of the originals)
    o1=load('neto1.bmp').astype(int); o6=a.astype(int)
    delta=o1-o6
    n1=(n6.astype(int)+delta).clip(0,255).astype(np.uint8)
    return n6,n1,m

