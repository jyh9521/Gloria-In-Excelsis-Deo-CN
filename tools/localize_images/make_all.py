"""Regenerate assets/localized/*.png from the pristine original images.

Every localized picture is the ORIGINAL artwork with only the Korean lettering removed
(inpainting) and Chinese drawn in the original's lettering style. build_images.ps1 then just
converts these PNGs to the game's BMP/JPG files, so building the patch needs neither Python
nor the original images.

Requirements (dev only): Python 3, pillow, numpy, opencv-contrib-python-headless,
fonts Noto Sans/Serif CJK + WenQuanYi Zen Hei (Debian: fonts-noto-cjk fonts-wqy-zenhei).
Usage:  python3 tools/localize_images/make_all.py   (GLORIA_ORIG_DATA=<dir> to override work/orig_game/data)
Takes ~10 minutes (frequency-selective inpainting is slow).
"""
import os, sys
from concurrent.futures import ProcessPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import *
OUT=os.path.join(ASSETS,'localized')

def job(key):
    import gen_menu, gen_back, gen_bat, gen_town, gen_map, gen_misc
    if key=='menus':
        r,_=gen_menu.build_menus(); return r
    if key=='menu_back.bmp': return {key:gen_back.build_back()[0]}
    if key=='batlmenu.bmp': return {key:gen_bat.build_bat()}
    if key=='map':
        n6,n1,_=gen_map.build_map(); return {'neto6.bmp':n6,'neto1.bmp':n1}
    if key in gen_town.TOWNS: return {key:gen_town.build_town(key)}
    f={'developer.bmp':gen_misc.build_developer,'cookbmp.bmp':gen_misc.build_cook,'gameover.bmp':gen_misc.build_gameover,
       'TEAMSNG.BMP':gen_misc.build_teamsng,'SWORD.JPG':gen_misc.build_sword}[key]
    return {key:f()}

if __name__=='__main__':
    import gen_town
    os.makedirs(OUT,exist_ok=True)
    keys=['menus','menu_back.bmp','batlmenu.bmp','map','developer.bmp','cookbmp.bmp','gameover.bmp','TEAMSNG.BMP','SWORD.JPG']+list(gen_town.TOWNS)
    only=set(sys.argv[1:])
    if only: keys=[k for k in keys if k in only]
    with ProcessPoolExecutor(os.cpu_count()) as ex:
        for res in ex.map(job,keys):
            for name,img in res.items():
                Image.fromarray(img).save(os.path.join(OUT,name+'.png'),optimize=True)
                print('[OK]',name,flush=True)
