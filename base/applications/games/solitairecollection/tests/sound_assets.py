"""Verify every event and compare installed recordings to the authorized masters."""
from pathlib import Path
import hashlib
import json
import wave

root=Path(__file__).resolve().parents[1]
sounds=root/"Assets/sounds"
events="pickup placement dealing flipping invalid foundation undo hint victory achievement interface".split()
for event in events:
    path=sounds/(event+".wav")
    with wave.open(str(path)) as src:
        assert src.getsampwidth()==2 and src.getnchannels() in (1,2)
        assert 8000<=src.getframerate()<=96000 and 0<src.getnframes()
        assert path.stat().st_size<=2097152 and any(src.readframes(src.getnframes()))
records=json.loads((sounds/"source-takes.json").read_text())
for event,record in records.items():
    source,=list((root/"Sounds").rglob(record["source"]))
    assert hashlib.sha256(source.read_bytes()).hexdigest()==record["sha256"]
    path=sounds/(event+".wav")
    assert hashlib.sha256(path.read_bytes()).hexdigest()==record["installed_sha256"]
    with wave.open(str(source)) as master,wave.open(str(path)) as output:
        assert master.getparams()[:3]==output.getparams()[:3]
        master.setpos(record["start_frame"])
        frames=record["end_frame"]-record["start_frame"]
        assert output.getnframes()==frames
        assert master.readframes(frames)==output.readframes(frames)
print(f"{len(events)} event files validated. {len(records)} recordings match original PCM frame-for-frame.")

