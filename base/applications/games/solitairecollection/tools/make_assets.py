"""Regenerate original placeholder artwork. Optional build tool: Python + Pillow."""
from pathlib import Path
from PIL import Image, ImageDraw
import math, wave, struct, json, random
root=Path(__file__).resolve().parents[1]/"Assets"
for d in ("faces","large","backs","backgrounds","thumbnails","achievements","sounds","animations"):
    (root/d).mkdir(parents=True,exist_ok=True)
# Original monoline outlines, expressed on a six-by-ten grid.
glyphs = {
    "A":[[(0,10),(3,0),(6,10)],[(1,7),(5,7)]],
    "2":[[(0,2),(1,0),(5,0),(6,2),(6,4),(0,10),(6,10)]],
    "3":[[(0,0),(5,0),(6,2),(5,5),(2,5)],[(5,5),(6,7),(6,9),(5,10),(0,10)]],
    "4":[[(5,10),(5,0),(0,7),(6,7)]],
    "5":[[(6,0),(0,0),(0,5),(5,5),(6,6),(6,9),(5,10),(0,10)]],
    "6":[[(6,0),(2,0),(0,3),(0,9),(1,10),(5,10),(6,9),(6,6),(5,5),(0,5)]],
    "7":[[(0,0),(6,0),(2,10)]],
    "8":[[(1,0),(5,0),(6,1),(6,4),(5,5),(1,5),(0,4),(0,1),(1,0)],[(1,5),(0,6),(0,9),(1,10),(5,10),(6,9),(6,6),(5,5)]],
    "9":[[(6,5),(1,5),(0,4),(0,1),(1,0),(5,0),(6,1),(6,8),(4,10),(1,10)]],
    "1":[[(0,2),(3,0),(3,10)],[(0,10),(6,10)]],
    "0":[[(2,0),(4,0),(6,2),(6,8),(4,10),(2,10),(0,8),(0,2),(2,0)]],
    "J":[[(1,0),(6,0)],[(5,0),(5,8),(4,10),(1,10),(0,8)]],
    "Q":[[(2,0),(4,0),(6,2),(6,8),(4,10),(2,10),(0,8),(0,2),(2,0)],[(3,7),(7,11)]],
    "K":[[(0,0),(0,10)],[(6,0),(0,6)],[(2,4),(6,10)]],
}
def rank_mark(d,x,y,name,height,color):
    unit=height/10
    for i,char in enumerate(name):
        for stroke in glyphs[char]:
            pts=[(x+(8*i+a)*unit,y+b*unit) for a,b in stroke]
            d.line(pts,fill=color,width=max(2,round(unit*1.2)),joint="curve")
def symbol(d,x,y,r,s,color):
    if s==1:
        d.ellipse((x-r,y-r*.8,x,y+r*.12),fill=color);d.ellipse((x,y-r*.8,x+r,y+r*.12),fill=color)
        d.polygon([(x-r,y-r*.15),(x+r,y-r*.15),(x,y+r)],fill=color)
    elif s==3:d.polygon([(x,y-r),(x+r*.75,y),(x,y+r),(x-r*.75,y)],fill=color)
    else:
        if s==0:
            d.polygon([(x,y-r),(x+r*.88,y),(x-r*.88,y)],fill=color)
            for off in (-.43,.43):d.ellipse((x+(off-.45)*r,y-.32*r,x+(off+.45)*r,y+.52*r),fill=color)
        else:
            for a,b in ((0,-.48),(-.48,.08),(.48,.08)):
                d.ellipse((x+(a-.48)*r,y+(b-.48)*r,x+(a+.48)*r,y+(b+.48)*r),fill=color)
        d.polygon([(x,y),(x+r*.32,y+r),(x-r*.32,y+r)],fill=color)
names=["A","2","3","4","5","6","7","8","9","10","J","Q","K"]
for s in range(4):
    for i,name in enumerate(names):
        im=Image.new("RGBA",(180,250));d=ImageDraw.Draw(im)
        d.rounded_rectangle((1,1,178,248),radius=11,fill="#fffaf0",outline="#bcb196",width=2)
        col="#b73239" if s%2 else "#203d3d"
        rank_mark(d,11,10,name,23,col)
        symbol(d,65 if name=="10" else 46,24,8,s,col)
        # The top index stays readable when tableaus overlap vertically.
        if 1 <= i <= 9:
            count=i+1
            pairs=count//2
            for j in range(pairs):
                y=68+j*(110/max(1,pairs-1))
                for x in (58,122):symbol(d,x,y,12,s,col)
            if count%2:symbol(d,90,124,12,s,col)
        else:
            if i>9:d.rounded_rectangle((34,57,146,190),18,outline=col,width=2)
            symbol(d,90,124,35,s,col)
        rank_mark(d,145 if len(name)==1 else 130,213,name,21,col)
        im.save(root/"faces"/f"{s*13+i:02}.png")
        im=Image.new("RGBA",(180,250));d=ImageDraw.Draw(im)
        d.rounded_rectangle((1,1,178,248),11,fill="white",outline="#555555",width=3)
        rank_mark(d,11,9,name,34,col)
        symbol(d,85 if name=="10" else 57,27,12,s,col)
        symbol(d,90,145,48,s,col)
        im.save(root/"large"/f"{s*13+i:02}.png")
for theme,bg,ink in (("jade","#175653","#91c0a4"),("indigo","#423758","#baa1ba")):
    im=Image.new("RGBA",(180,250));d=ImageDraw.Draw(im)
    d.rounded_rectangle((1,1,178,248),11,fill="#eae2c9")
    d.rounded_rectangle((7,7,172,242),8,fill=bg)
    for x in range(18,168,12):
        for y in range(20,236,14):
            d.polygon([(x,y-4),(x+3,y),(x,y+4),(x-3,y)],outline=ink)
    d.ellipse((54,89,126,161),fill=bg,outline=ink,width=2);symbol(d,90,124,22,0,ink)
    im.save(root/"backs"/(theme+".png"))
    rng=random.Random(23);im=Image.new("RGB",(160,160));rgb=tuple(int(bg[i:i+2],16) for i in (1,3,5))
    im.putdata([tuple(max(0,min(255,v+n)) for v in rgb) for n in [rng.randint(-3,3) for _ in range(160*160)]])
    im.save(root/"backgrounds"/(theme+".png"))
from make_table_previews import make_previews
make_previews(root)
for idx,name in enumerate(("first_win","five_wins","daily_win")):
    im=Image.new("RGBA",(96,96));d=ImageDraw.Draw(im);d.ellipse((4,4,91,91),fill="#23443d",outline="#dec492",width=3)
    symbol(d,48,47,20,idx,"#e8d9ab");im.save(root/"achievements"/(name+".png"))
for name,notes in (("move",[360]),("win",[392,494,587])):
    with wave.open(str(root/"sounds"/(name+".wav")),"wb") as w:
        w.setparams((1,2,22050,0,"NONE","not compressed"))
        for hz in notes:
            w.writeframes(b"".join(struct.pack("<h",int(2600*math.sin(2*math.pi*hz*i/22050)*math.exp(-i/510))) for i in range(2600)))
(root/"animations"/"movement.ini").write_text("[motion]\nmove_ms=165\ntransition_ms=200\n",encoding="ascii")


icon=Image.new("RGBA",(256,256));d=ImageDraw.Draw(icon)
d.rounded_rectangle((5,5,251,251),50,fill="#244e43",outline="#ccb384",width=6)
symbol(d,128,126,82,0,"#ecddb7")
icon.save(root/"collection.ico",sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128),(256,256)])
