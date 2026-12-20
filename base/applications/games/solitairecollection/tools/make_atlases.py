"""Build optional runtime sheets from canonical individual PNGs."""
from pathlib import Path
from PIL import Image,ImageChops
root=Path(__file__).resolve().parents[1]/"Assets"
for folder in [root/"faces",root/"large",*sorted((root/"packs").glob("*/faces"))]:
    with Image.open(folder/"00.png") as first:
        width,height=first.size
    sheet=Image.new("RGBA",(13*width,4*height))
    for i in range(52):
        with Image.open(folder/f"{i:02}.png") as im:
            if im.size!=(width,height):raise ValueError(folder)
            sheet.paste(im.convert("RGBA"),((i%13)*width,(i//13)*height))
    sheet.save(folder/"atlas.png")
    with Image.open(folder/"atlas.png") as saved:
        for i in range(52):
            x=i%13*width;y=i//13*height
            with Image.open(folder/f"{i:02}.png") as im:
                assert saved.crop((x,y,x+width,y+height)).tobytes()==im.convert("RGBA").tobytes()

