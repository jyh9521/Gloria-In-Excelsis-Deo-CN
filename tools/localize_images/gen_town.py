from common import *
from gen_bat import glow_text, text_layer, apply_glow
SANS=FONT_DIR+'NotoSansCJK-Regular.ttc'
A=ASSETS
def town_mask(a, x0=200, y0=95):
    a=a.astype(int); R,G,B=a[...,0],a[...,1],a[...,2]
    core=((R-B>38)&(R>140)&(G>140))|((R-B>26)&(R>205)&(G>200))
    core[:y0,:]=False; core[:,:x0]=False
    core=core.astype(np.uint8)*255
    near=cv2.dilate(core,np.ones((9,9),np.uint8))>0
    halo=(R-B>24)&near
    m=(core>0)|halo
    m=cv2.dilate(m.astype(np.uint8)*255,np.ones((3,3),np.uint8))
    # English art title (charcoal letters with a pale halo) in the top-left corner
    L=a.mean(2); t=np.zeros(L.shape,np.uint8); t[:106,:470]=(L[:106,:470]<160)
    n,lab,st,_=cv2.connectedComponentsWithStats(t,8)
    keep=np.zeros(n,bool)
    for i in range(1,n):   # letters sit in the band; sketch lines (e.g. Bairan's spire) rise from below
        y,h=st[i,1],st[i,3]; keep[i]= y<50 and y+h<100
    t=keep[lab].astype(np.uint8)
    t=cv2.dilate(t*255,np.ones((11,11),np.uint8))
    return m|t
def clean_town(name, donor=None, best=True):
    a=load(name); m=town_mask(a)
    smooth=fsr(a,m>0,best)
    if donor is None: return smooth, m
    plate=np.array(Image.open(A+donor).convert('RGB').resize((640,480),Image.LANCZOS)).astype(float)
    # keep the donor's sketch texture but the original's local tone
    lf_o=cv2.GaussianBlur(smooth.astype(float),(0,0),6); lf_a=cv2.GaussianBlur(plate,(0,0),6)
    tex=plate-lf_a+lf_o
    # only borrow texture where the original around the text is sketched (not plain clouds)
    g=cv2.cvtColor(a,cv2.COLOR_RGB2GRAY).astype(float); valid=(m==0).astype(float)
    hp=np.abs(g-cv2.GaussianBlur(g,(0,0),2))*valid
    act=cv2.blur(hp,(25,25))/(cv2.blur(valid,(25,25))+1e-3)
    wtex=np.clip((act-2.0)/3.0,0,1)
    mf=cv2.GaussianBlur((m>0).astype(float),(0,0),1.2)
    w=(mf*wtex)[...,None]; ws=(mf*(1-wtex))[...,None]
    out=a.astype(float)*(1-mf[...,None])+tex*w+smooth.astype(float)*ws
    return out.clip(0,255).astype(np.uint8), m

TOWNS={
 'AIAS.JPG':('town_clean_aias.jpg','艾亚斯',"卡米安南部的地区都市，\n毗邻维德希尔山脉的山岳之城。\n\n此地以盛产白桦树而闻名，\n拉米草与白桦交织的白色森林，\n自古以来便被尊为神圣之地。\n\n这里也是神枪骑士利奈尔德的故乡，\n以及他所属的艾亚斯家族的领地。"),
 'ANXID.JPG':('town_clean_anxid.jpg','安西德',"位于大陆最北端的海滨城市，\n因半浸于海水中的独特风貌，\n而成为闻名遐迩的观光胜地。\n\n这里是传说勇者斯普拉诺克斯的故乡，\n他与邪龙梅尔戈拉德决战后在此长眠，\n城中建有斯普拉诺克斯纪念馆。\n\n安西德的魔法学院同样声名远播，\n培养出了众多杰出的魔法师。"),
 'BAIRAN.JPG':('town_clean_bairan.jpg','拜兰',"罗安王国东北边境的要塞都市，\n拥有独特的两层塔式城防结构。\n\n这座要塞在历史上从未被攻陷过，\n与卡米安首都卡米利昂并称为\n史上最强的军事建筑，\n目前由铁腕骑士团驻守在此。\n\n高耸于地面之上的第 2 层为军事区，\n由铁腕骑士团驻扎把守，\n最顶端的第 3 层则居住着城中居民。"),
 'KAMILIUM.JPG':('','卡米利昂',"宣告卡米安千年王国诞生而建，\n是卡米安的首都，也是最强的要塞都市。\n\n卡米安特有的拱形建筑风格、\n黑色石板铺就的街道与双重城墙外郭，\n无不彰显着这座要塞都市的威严。\n\n城北的卡米利昂战斗学院、\n城东的斗兽场皆负盛名，\n城西还坐落着老骑士巴斯卡尔的宅邸。"),
 'MATILAD.JPG':('','马蒂拉德',"卡米安北方边境的防御都市，\n毗邻莫朗、罗安等地的军事要冲。\n\n虽然驻扎着卡米安最强的黄金十字圣骑士团，\n但因领主玛蒂亚家族的品味与喜好，\n这座城市也兼具艺术文化之都的风采。\n\n城北的歌剧院久负盛名，\n经常上演众多传世歌剧名作。"),
 'MEDIVALD.JPG':('town_clean_medivald.jpg','梅迪瓦尔德',"位于罗安王国西部的要塞都市。\n以梅迪瓦尔德大教堂而闻名，\n其中封印着死灵骑士萨菲斯的遗物。\n\n独特的外墙专为防御而建，\n因毗邻罗安、卡米安等军事重地，\n长年处于邻国的威胁之下。\n\n如今因与罗安开战，\n钢铁蛙重甲骑士团正驻守于此。"),
 'melroam.jpg':('town_clean_melroam.jpg','梅尔罗安',"罗安王国为贵族子弟兴建的\n大陆西北部的大学城，\n汇聚了各国的贵族青年。\n\n在「培养更具教养与才干之英才」的\n建校理念之下，这里开展着\n政治学、历史学、战术学、魔法学等\n丰富多样的教育课程。\n\n大多数学生在普通宿舍生活，\n而王室子弟则住在特设宿舍——\n卡米安馆与罗安馆之中。"),
 'PAROLA.JPG':('town_clean_parola.jpg','帕罗拉',"位于大陆北方的罗安王国首都。\n整座城市跨河而建，\n宛如漂浮在江面上的王宫久负盛名。\n\n帕罗拉以多层建筑居多、\n色彩绚丽斑斓而著称，\n被誉为大陆最美丽的都市。\n\n此外，城市东侧的大寺院\n也是现任教皇厅的所在地。"),
 'ZED.JPG':('','泽德',"泽德是罗安王国的商业重镇，\n以城西的大图书馆闻名于世，\n市民们至今仍为百年前成功守住城市\n免遭卡米安侵略而深感自豪。\n\n这里是暴风骑士团的总部所在地，\n也是罗安的商业与行政中心。\n城东的「杰罗姆商会」便是其缩影——\n依托遍布全大陆的庞大流通网络\n与雄厚资本，已发展为现代企业般的规模。"),
}
SERIFB=FONT_DIR+'NotoSerifCJK-Bold.ttc'
def art_title(a, title):
    """Chinese version of the card's corner title: flat charcoal letters, tall and narrow,
    with the original's thin warm-white halo."""
    H,W=a.shape[:2]; f=F(SERIFB,66)
    gap=6; widths=[f.getlength(ch) for ch in title]
    tw=sum(widths)+gap*(len(title)-1)
    m=Image.new('L',(int(tw)+40,100),0); d=ImageDraw.Draw(m); x=20
    for ch,w in zip(title,widths): d.text((x,50),ch,font=f,fill=255,anchor='lm'); x+=w+gap
    sx=0.86                                  # condense like the art-nouveau capitals
    m=m.resize((int(m.width*sx),m.height),Image.LANCZOS)
    full=Image.new('L',(W,H),0); full.paste(m,(14-int(20*sx),0))
    t=np.array(full).astype(float)/255
    halo=(cv2.GaussianBlur(cv2.dilate(t,np.ones((5,5))),(0,0),1.6)*1.6).clip(0,1)[...,None]
    c=a.astype(float)
    c=c*(1-halo*0.85)+np.array((255,250,240),float)*halo*0.85
    tt=t[...,None]; c=c*(1-tt)+np.array((74,74,76),float)*tt
    return c.clip(0,255).astype(np.uint8)
LAYOUT={'ZED.JPG':dict(x=274,y_head=97,y_body=133)}
def render_town(clean, title, body, x=240, y_head=108, y_body=143, pitch=25, right=632):
    fh=F(SANS,24); fb=F(SANS,18)
    H,W=clean.shape[:2]
    items=[(title,(x,y_head),fh,'lt',2)]
    for i,line in enumerate(body.split('\n')):
        if not line: continue
        f=fb; tr=2.0
        while True:
            gw=sum(f.getlength(ch) for ch in line)
            if gw+tr*(len(line)-1)<=right-x: break
            if tr>0: tr=max(0.0,(right-x-gw)/max(1,len(line)-1)); continue
            f=F(SANS,f.size-1)
        items.append((line,(x,y_body+i*pitch),f,'lt',tr))
    t=text_layer((W,H),items)
    clean=art_title(clean,title)
    return apply_glow(clean,t,fill=(255,255,140),glow=(255,255,225),gain=1.3,radius=1.3,glow_dilate=1,strength=0.65,edge=(150,140,50),edge_alpha=0.55)
def build_town(name):
    donor,title,body=TOWNS[name]
    # towns with a pre-cleaned plate borrow its sketch texture under the old text; others use FSR only
    c,_=clean_town(name,donor or None,best=not donor)
    return render_town(c,title,body,**LAYOUT.get(name,{}))
