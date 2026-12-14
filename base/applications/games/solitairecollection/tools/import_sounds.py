"""Install one supplied PCM take per matching event. Leave source recordings intact."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import wave

def import_take(source,dest):
    with wave.open(str(source),"rb") as audio:
        channels,bits,rate,n,_,_=audio.getparams()
        if channels not in (1,2) or bits!=2 or not 8000<=rate<=96000 or n>rate*10:
            raise ValueError(f"Unsupported PCM format: {source}")
        data=audio.readframes(n)
    frames=list(struct.iter_unpack("<"+"h"*channels,data))
    active=[i for i,frame in enumerate(frames) if max(map(abs,frame))>=80]
    if not active:raise ValueError(f"Silent recording: {source}")
    first=max(0,active[0]-rate//200)
    last=min(n,active[-1]+1+rate//40)
    with wave.open(str(dest),"wb") as audio:
        audio.setparams((channels,2,rate,0,"NONE","not compressed"))
        audio.writeframes(data[first*2*channels:last*2*channels])
    return {"source":source.name,"sha256":hashlib.sha256(source.read_bytes()).hexdigest(),
            "start_frame":first,"end_frame":last,"installed_sha256":hashlib.sha256(dest.read_bytes()).hexdigest()}

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("source",type=Path)
    parser.add_argument("output",type=Path)
    args=parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    records={}
    mapping={"Card Pickup":"pickup","Card Placement":"placement","Card Flip":"flipping","Card Deal":"dealing","Invalid Move":"invalid","Foundation Move":"foundation","Undo":"undo","Hint":"hint","Victory":"victory","Achievement":"achievement","Interface":"interface"}
    for directory,event in mapping.items():
        if not (args.source/directory).is_dir():continue
        takes=sorted((args.source/directory).glob("*.wav"))
        if not takes:raise ValueError(f"Missing WAV: {directory}")
        records[event]=import_take(takes[0],args.output/(event+".wav"))
    (args.output/"source-takes.json").write_text(json.dumps(records,indent=2)+"\n",encoding="utf-8")
    print("Installed "+", ".join(records))

