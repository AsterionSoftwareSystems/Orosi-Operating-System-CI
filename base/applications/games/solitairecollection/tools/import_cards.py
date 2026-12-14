"""Import the two Orosi French-suit families. Never alter the art inventory."""
import argparse, hashlib, json
from pathlib import Path
from collections import Counter
from PIL import Image
root=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser()
p.add_argument("inventory",type=Path)
src=p.parse_args().inventory
cards=src/"10_graficos_pendientes/cards"
art=cards/"propuestas_orosi"
records=json.loads((art/"manifest_complete.json").read_text(encoding="utf-8-sig"))["assets"]
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
assert digest(cards/"Orosi_Cards_completo.zip")==json.loads((cards/"ENTREGA_CARDS.json").read_text(encoding="utf-8-sig"))["zip_sha256"]
sources=[]
for r in records:
    source=art/r["file"]
    if digest(source)!=r["sha256"]:raise ValueError(source)
    rid=r["resource_id"]
    if r["family"]!="default" or not (1<=rid<=52 or 54<=rid<=65):continue
    if r["original_sha256"]==r["sha256"]:raise ValueError("inherited art")
    pack=root/"Assets/packs"/r["style"]
    label={"clasica_renovada":"Classic engraving","orosi_geometrica":"Orosi geometric"}[r["style"]]
    pack.mkdir(parents=True,exist_ok=True)
    (pack/"pack.ini").write_text("[pack]\nversion=1\nname="+label+"\n",encoding="ascii")
    if rid<=52:
        index=[2,3,1,0][(rid-1)//13]*13+(rid-1)%13
        dest=pack/"faces"/f"{index:02}.png"
    else:dest=pack/"backs"/(source.stem+".png")
    dest.parent.mkdir(exist_ok=True)
    with Image.open(source) as im:im.convert("RGB").save(dest)
    sources.append({"source":source.relative_to(src).as_posix(),"source_sha256":r["sha256"],"resource_id":rid,"installed":dest.relative_to(root).as_posix(),"installed_sha256":digest(dest)})
assert len(sources)==128
files=[f for f in src.rglob("*") if f.is_file()]
report={"collection":src.name,"files_scanned":len(files),"folders":dict(Counter(f.relative_to(src).parts[0] for f in files)),"verified_manifest_entries":len(records),"imported":sources}
(root/"Assets/packs/provenance.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
print(len(files),"files inventoried;",len(records),"hashes verified;",len(sources),"images integrated.")

