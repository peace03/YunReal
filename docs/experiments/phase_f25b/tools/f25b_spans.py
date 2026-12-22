import json,os,sys,shutil
from f25b_common import REPO,TMP,SHOTS
sys.path.insert(0, os.path.join(REPO,"docs","experiments","phase_d1a","tools"))
from mcp_session import Session
C=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "audio_gen_cache")
K={"l1_neutral":("0922fa551e05c9195866b4905fb4a269","neutral"),"l2_joy":("e1d6159e6835b6bffc9acf52bf33059b","joy"),"l3_fear":("398f7ab0336eb63ec36dbdaf7aa5a7a0","fear")}
d=os.path.join(REPO,"build","yr231"); os.makedirs(d,exist_ok=True)
s=Session("samples/skyline42/skyline42_f2a_face.yun.scene.json",width=640,height=360,log=os.path.join(TMP,"spans.log"))
try:
    for l,(k,e) in K.items():
        w=os.path.join(d,l+".wav"); shutil.copy2(os.path.join(SHOTS,l+".wav"),w)
        ph=json.load(open(os.path.join(C,k+".tts.json"),encoding="utf-8"))["text"]["phonemes"]
        r=s.call("facial.bake_lipsync",wav=w,phonemes=ph,output_path=os.path.join(d,l+".fallback.yfacial.json"),emotion=e,emotion_strength=0.6 if e!="neutral" else 0.0)
        json.dump(r["spans"],open(os.path.join(TMP,l+".spans.json"),"w")); print(l,[ (x["viseme"],round(x["start_s"],2),round(x["end_s"],2)) for x in r["spans"] if x["viseme"]=="PP"])
finally: s.close()
