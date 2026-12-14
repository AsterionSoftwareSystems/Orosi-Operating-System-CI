"""Paint the five library illustrations from original Orosi playing cards."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter, ImageOps

def make_previews(root):
    palettes = {
        'klondike': ('#102e27','#426d56'),
        'spider': ('#342735','#795064'),
        'freecell': ('#183446','#537486'),
        'pyramid': ('#483425','#946c49'),
        'tripeaks': ('#292e48','#626783'),
    }
    for game,(edge,center) in palettes.items():
        gradient=Image.radial_gradient('L').resize((770,520)).crop((65,110,705,410))
        image=ImageOps.colorize(gradient,center,edge).convert('RGBA')
        decoration=Image.new('RGBA',image.size)
        pen=ImageDraw.Draw(decoration)
        for inset,alpha in ((12,105),(17,50)):
            pen.rounded_rectangle((inset,inset,639-inset,299-inset),radius=12,
                                  outline=(219,195,141,alpha),width=1)
        for x in (26,614):
            pen.polygon(((x,144),(x+4,150),(x,156),(x-4,150)),fill=(231,208,155,155))
        image.alpha_composite(decoration)
        def card(index,x,y,width):
            height=round(width*1.39)
            bounds=(width,height)
            file=root/'backs/jade.png' if index is None else root/'faces'/f'{index:02}.png'
            with Image.open(file) as original:
                face=original.convert('RGBA').resize(bounds,Image.Resampling.LANCZOS)
            shadow=Image.new('RGBA',(width+12,height+12))
            ImageDraw.Draw(shadow).rounded_rectangle((5,6,width+5,height+6),radius=4,fill=(5,12,10,115))
            image.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(3)),(x-3,y-2))
            image.alpha_composite(face,(x,y))
        if game=='klondike':
            for col,front in enumerate((12,24,10,22,8)):
                for row in range(col+1):
                    card(front if row==col else None,104+col*90,58+row*21,72)
        elif game=='spider':
            for col,run in enumerate(((None,12,11,10),(None,None,9,8,7,6),(None,None,None,5,4),(None,3,2,1,0))):
                for row,face in enumerate(run):
                    card(face,124+col*105,27+row*25,72)
        elif game=='freecell':
            slots=ImageDraw.Draw(image)
            for col in range(4):
                x=94+col*61
                slots.rounded_rectangle((x,32,x+47,97),radius=4,outline='#b1bbaf',width=2)
            card(23,155,32,47)
            for col,idx in enumerate((0,13,26,39)):
                card(idx,361+col*54,32,47)
            for col,idx in enumerate((12,18,29,45,9,24,31,43)):
                card(idx,95+col*57,136+col%2*13,49)
        elif game=='pyramid':
            for row in range(5):
                for col in range(row+1):
                    card(((row*(row+1)//2+col)*17+3)%52,286-row*35+col*70,25+row*38,66)
        else:
            for row,count in enumerate((3,6,9,10)):
                for col in range(count):
                    unit=(1.5+col*3 if row==0 else
                          1+col+col//2 if row==1 else .5+col if row==2 else col)
                    card(None if row<3 else (col*7+2)%52,65+round(unit*51),43+row*47,51)
        image.convert('RGB').save(root/'thumbnails'/(game+'.png'))

if __name__=='__main__':
    make_previews(Path(__file__).resolve().parents[1]/'Assets')
