from common import *
from gen_menu import paste_logo
def build_back():
    a=load('menu_back.bmp')
    x0,y0,x1,y1=425,420,636,478
    r=a[y0:y1,x0:x1].astype(int); R,G,B=r[...,0],r[...,1],r[...,2]
    m=(r.max(2)<45)|((R>150)&(R-G>60))
    big=np.zeros(a.shape[:2],np.uint8); big[y0:y1,x0:x1]=m*255
    big=cv2.dilate(big,np.ones((5,5),np.uint8))
    out=fsr(a,big>0)
    return paste_logo(out,532,478,200), big

