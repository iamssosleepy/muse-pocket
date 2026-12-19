from PIL import Image,ImageDraw,ImageFont
from fontTools.ttLib import TTFont
import numpy as np
font=ImageFont.truetype('TC.ttf',24,layout_engine=ImageFont.Layout.BASIC)
font.set_variation_by_axes([500])
c=TTFont('TC.ttf').getBestCmap()
ranges=[(0x3000,0x3100),(0x3100,0x3200),(0x3400,0xa000),(0xff00,0xfff0),(0x2000,0x2100)]
print(len(c),[x for x in '臺灣閱讀器聽說國語繁體龍鬱溫暖電子紙還有嗎？' if ord(x) not in c])
with open('tc.bin','wb') as f:
 f.write(b'ETC24V01'+bytes(24))
 for a,b in ranges:
  for cp in range(a,b):
   im=Image.new('L',(24,24))
   if cp in c:
    d=ImageDraw.Draw(im)
    x,y,r,t=font.getbbox(chr(cp),anchor='ls')
    d.text(((24-r-x)//2,min(21,24-t) if -y<=21 else -y),chr(cp),fill=255,font=font,anchor='ls')
   v=np.asarray(im).reshape(-1)>>4
   f.write(((v[::2]<<4)|v[1::2]).tobytes())
 print(f.tell())
