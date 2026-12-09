from common import *
LOGO=Image.open(ASSETS+'logo_cn_alpha.png')
F12=ImageFont.truetype(WQY,12,index=1)
def text_mask(size,lines,x,y,right,pitch=13,font=F12,width=None):
    m=Image.new('L',size,0); d=ImageDraw.Draw(m); d.fontmode='1'
    for i,t in enumerate(lines):
        w=d.textlength(t,font=font)
        xx = x-w if right else x
        d.text((round(xx),y+i*pitch),t,font=font,fill=255)
    return np.array(m)
def blend(a,mask,color,alpha):
    a=a.astype(float); k=(mask/255.0*alpha)[...,None]
    return (a*(1-k)+np.array(color,float)*k).round().clip(0,255).astype(np.uint8)
def remove_logo_top(a):
    y0,y1,x0,x1=0,118,60,600
    r=a[y0:y1,x0:x1].astype(int); R,G,B=r[...,0],r[...,1],r[...,2]
    m=((r.max(2)<40)|((R>120)&(R-B>70)&(G>40)&(G<R*0.8))).astype(np.uint8)*255
    big=np.zeros(a.shape[:2],np.uint8); big[y0:y1,x0:x1]=m
    big=cv2.dilate(big,np.ones((5,5),np.uint8))
    return cv2.inpaint(a,big,9,cv2.INPAINT_TELEA)
def paste_logo(a,cx,bottom,w):
    im=Image.fromarray(a).convert('RGBA')
    h=round(LOGO.height*w/LOGO.width); L=LOGO.resize((w,h),Image.LANCZOS)
    im.alpha_composite(L,(round(cx-w/2),round(bottom-h)))
    return np.array(im.convert('RGB'))
ITEMS=[ # (x,firstLineY,right, lines)
 (8,  173,False,["开始新的游戏。","若此前已有存档，","将从最新的存档继续游戏。"]),
 (632,170,True, ["读取指定的存档数据。","若此前没有保存过游戏，","则无法使用此功能。"]),
 (10, 295,False,["调整游戏的画面、音效，","以及操作方式与难度等","各项设置。"]),
 (631,295,True, ["查看参与本作制作的","各部门制作人员名单","以及其他寄语信息。"]),
 (10, 428,False,["查看游戏中隐藏的奖励要素。"]),
 (630,427,True, ["退出游戏。"]),
]
def build_menus():
    on=load('menu_on.bmp'); off=load('menu_off.bmp')
    # Korean descriptions are pure-white bitmap text in menu_on; same glyph positions in menu_off
    km=np.zeros(on.shape[:2],np.uint8)
    k3=np.ones((3,3),np.uint8)
    for (x,y,w,h) in [(6,170,232,40),(410,168,226,37),(6,293,232,38),(410,293,226,37),(6,427,232,13),(420,425,216,13)]:
        # text rows = rows holding pure-white glyph pixels in menu_on
        rows=np.where((on[y:y+h,x:x+w].min(2)==255).any(1))[0]+y
        rowmask=np.zeros(on.shape[0],bool); rowmask[rows]=True
        for img,thr in ((on,22),(off,10)):
            L=img.max(2).astype(np.uint8)
            th=cv2.morphologyEx(L,cv2.MORPH_TOPHAT,k3).astype(int)
            mm=(th>thr); mm[~rowmask,:]=False
            km[y:y+h,x:x+w]|=(mm[y:y+h,x:x+w]*255).astype(np.uint8)
    a=0.21
    sel=km>0
    offf=off.astype(float); onf=on.astype(float)
    offc=offf.copy(); offc[sel]=((offf[sel]-a*255)/(1-a)).clip(0,255)
    # menu_on: rebuild text pixels from the cleaned menu_off via a local colour ratio fitted on non-text neighbours
    k1=cv2.dilate(km,np.ones((3,3),np.uint8))
    oninp=cv2.inpaint(on,k1,3,cv2.INPAINT_TELEA).astype(float)
    ratio=cv2.GaussianBlur(oninp,(0,0),3)/(cv2.GaussianBlur(offc,(0,0),3)+1.0)
    sel=k1>0
    onc=onf.copy(); onc[sel]=(offc*ratio)[sel].clip(0,255)
    on2=onc.round().astype(np.uint8)
    # menu_off: faint soft-edged text cannot be un-blended cleanly -> frequency-selective inpaint
    off2=fsr(off,cv2.dilate(km,np.ones((3,3),np.uint8))>0)
    al=a
    res={}
    for name,a,alpha in (('menu_on.bmp',on2,1.0),('menu_off.bmp',off2,al)):
        a=remove_logo_top(a)
        a=paste_logo(a,320,120,420)
        tm=np.zeros(a.shape[:2],np.uint8)
        for x,y,right,lines in ITEMS: tm=np.maximum(tm,text_mask((640,480),lines,x,y-1,right))
        a=blend(a,tm,(255,255,255),alpha)
        res[name]=a
    return res,km

