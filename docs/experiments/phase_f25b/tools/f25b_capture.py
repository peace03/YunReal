import os,sys,shutil,math,wave
from f25b_common import REPO,TMP,SHOTS
sys.path.insert(0, os.path.join(REPO,"docs","experiments","phase_d1a","tools"))
from mcp_session import Session
from PIL import Image
CROP=(530,60,1390,1080); tag=sys.argv[1]; jobs=[a.split(":") for a in sys.argv[2:]]
os.makedirs(os.path.join(TMP,"cap"),exist_ok=True); CAP=f"build/yr231/cap_{tag}"
s=Session("samples/skyline42/skyline42_f2a_face.yun.scene.json",log=os.path.join(TMP,f"cap_{tag}.log"))
try:
    s.call("character.drive",lod="full"); s.call("render.profile_frame",frames=1,warmup_frames=0)
    for l,v,step in jobs:
        r=wave.open(os.path.join(SHOTS,l+".wav")); n=math.ceil(r.getnframes()*30/r.getframerate())
        for i in range(0,n,int(step)):
            out=os.path.join(TMP,"cap",f"{l}.{v}.{i:04d}.png")
            if os.path.exists(out): continue
            s.call("facial.play",clip=os.path.join(REPO,"build","yr231",f"{l}.{v}.yfacial.json"),layer="speech",start_s=i/30,speed=0.0,fade_in_s=0.0)
            d=os.path.join(REPO,CAP); shutil.rmtree(d,ignore_errors=True)
            s.call("render.capture_aov",width=1920,height=1080,aovs=["lit"],frames=24,output_dir=CAP,camera_entity="FaceCam")
            with Image.open(os.path.join(d,next(f for f in os.listdir(d) if f.endswith(".png")))) as im: im.convert("RGB").crop(CROP).save(out,compress_level=1)
        print(l,v,n,flush=True)
finally: s.close()
