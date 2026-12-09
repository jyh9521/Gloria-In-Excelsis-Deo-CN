"""Shared helpers for the localized-image generator (see make_all.py)."""
import os
import numpy as np, cv2
from PIL import Image, ImageDraw, ImageFont, ImageFilter
HERE=os.path.dirname(os.path.abspath(__file__))
REPO=os.path.normpath(os.path.join(HERE,'..','..'))
ASSETS=os.path.join(REPO,'assets')+os.sep
# Pristine original game data (CD2 extraction); override with GLORIA_ORIG_DATA
O=os.environ.get('GLORIA_ORIG_DATA',os.path.join(REPO,'work','orig_game','data'))+os.sep
FONT_DIR=os.environ.get('GLORIA_NOTO_DIR','/usr/share/fonts/opentype/noto')+os.sep   # Noto Sans/Serif CJK (OFL)
WQY=os.environ.get('GLORIA_WQY','/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc')        # WenQuanYi Zen Hei (bitmap strikes)
def load(n): return np.array(Image.open(O+n).convert('RGB')).astype(np.uint8)
def save(a,p): Image.fromarray(a).save(p)
def fsr(a, missing, best=True):
    """High-quality inpaint (frequency selective reconstruction). missing: bool/uint8 mask of pixels to rebuild."""
    src=cv2.cvtColor(a,cv2.COLOR_RGB2BGR); m=(np.asarray(missing)==0).astype(np.uint8); dst=np.zeros_like(src)
    cv2.xphoto.inpaint(src,m,dst,cv2.xphoto.INPAINT_FSR_BEST if best else cv2.xphoto.INPAINT_FSR_FAST)
    return cv2.cvtColor(dst,cv2.COLOR_BGR2RGB)
def F(path,size):
    return ImageFont.truetype(path,size,index=2 if path.endswith('.ttc') and 'Noto' in path else 0)
def shiftmap(a, missing):
    src=cv2.cvtColor(a,cv2.COLOR_RGB2LAB); m=(np.asarray(missing)==0).astype(np.uint8); dst=np.zeros_like(src)
    cv2.xphoto.inpaint(src,m,dst,cv2.xphoto.INPAINT_SHIFTMAP)
    return cv2.cvtColor(dst,cv2.COLOR_LAB2RGB)
