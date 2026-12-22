import os
os.chdir(os.environ["YR_F25B_WORK"])
import subprocess,wave,math,json,os,sys,numpy as np,imageio_ffmpeg
from PIL import Image,ImageDraw,ImageFont
SH=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_f2b_shots"); FF=imageio_ffmpeg.get_ffmpeg_exe(); PAD=8; PW,PH,BAR=640,759,96
B=ImageFont.truetype(r"C:\Windows\Fonts\malgunbd.ttf",24); S=ImageFont.truetype(r"C:\Windows\Fonts\malgun.ttf",16); M=json.load(open("measure.json"))
SETS={"f25b_character_before_after":[("v23","v2.3 보정 전","기존 리타깃"),("v23_fit","v2.3 보정 후","실제 립 틈에 맞춤"),("v30","v3.0 보정 전","기존 리타깃, 30 fps 풀이"),("v30_60_fit","v3.0 보정 후","실제 립 틈에 맞춤, 60 fps 풀이")],
"f25b_character_v30_lowerface_tuning":[("v30_60_fit","v3.0 공식값 1.0","lower_face_strength 1.0"),("v30_60_fit_lf1.2","v3.0 튜닝 1.2","공식값 아님"),("v30_60_fit_lf1.4","v3.0 튜닝 1.4","공식값 아님")]}
for name,K in SETS.items():
    for l in("l1_neutral","l2_joy","l3_fear"):
        w=os.path.join(SH,l+".wav"); r=wave.open(w); n=math.ceil(r.getnframes()*30/r.getframerate()); W,H=PW*len(K),(PH+BAR)//2*2
        out=os.path.join(SH,f"{name}_{l}.mp4"); assert not os.path.exists(out)
        p=subprocess.Popen([FF,"-v","error","-n","-f","rawvideo","-pix_fmt","rgb24","-s",f"{W}x{H}","-r","30","-i","-","-i",w,"-map","0:v","-map","1:a","-af",f"adelay={PAD*1000/30:.3f}:all=1,apad","-t",f"{(n+2*PAD)/30:.6f}","-c:v","libx264","-preset","slow","-crf","17","-pix_fmt","yuv420p","-c:a","aac","-b:a","192k","-ar","48000","-movflags","+faststart",out],stdin=subprocess.PIPE)
        raws=[]
        for i in range(n):
            im=Image.new("RGB",(W,H)); d=ImageDraw.Draw(im)
            for c,(v,a,b) in enumerate(K):
                im.paste(Image.open(f"cap/{l}.{v}.{i:04d}.png").resize((PW,PH),Image.LANCZOS),(c*PW,BAR)); g=M[v][l]["g"]
                d.text((c*PW+PW//2,26),"A2F-3D "+a,font=B,anchor="mm",fill=(255,205,120) if "튜닝" in a else "white"); d.text((c*PW+PW//2,56),b,font=S,anchor="mm",fill=(200,200,200))
                d.text((c*PW+PW//2,79),f"{l}  t={i/30:4.2f}s  립 간격 {g[min(i,len(g)-1)]:4.1f} mm",font=S,anchor="mm",fill=(170,170,170))
                if c: d.line((c*PW,0,c*PW,H),fill="white",width=2)
            raws.append(im.tobytes())
        for i in range(-PAD,n+PAD): p.stdin.write(raws[min(max(i,0),n-1)])
        p.stdin.close(); assert p.wait()==0; print(out)
