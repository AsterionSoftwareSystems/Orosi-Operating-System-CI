"""Regenerate Orosi's original linen/slate tables and event placeholders."""
import math
from pathlib import Path
import random
import struct
import wave
from PIL import Image

root=Path(__file__).resolve().parents[1]/"Assets"
for name,base,grain in (("linen",(215,205,179),3),("slate",(51,60,69),0)):
    rng=random.Random(31)
    pixels=[]
    for _ in range(96*96):
        offset=rng.randint(-grain,grain)
        pixels.append(tuple(v+offset for v in base))
    image=Image.new("RGB",(96,96));image.putdata(pixels)
    image.save(root/"backgrounds"/(name+".png"))

events=dict(pickup=420,placement=360,dealing=300,flipping=545,invalid=165,
            foundation=635,undo=270,hint=695,victory=785,achievement=935,interface=490)
for name,base in events.items():
    notes=(base,base*1.25,base*1.5) if name in ("victory","achievement") else (base,)
    with wave.open(str(root/"sounds"/(name+".wav")),"wb") as output:
        output.setparams((1,2,22050,0,"NONE","not compressed"))
        for hz in notes:
            output.writeframes(b"".join(struct.pack("<h",int(2400*math.sin(2*math.pi*hz*i/22050)*math.exp(-i/540))) for i in range(2800)))

