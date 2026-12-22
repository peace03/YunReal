import subprocess,sys,wave,math,numpy as np,f25b_common as E,f25b_mark as mark,moderngl,imageio_ffmpeg,os,json
from PIL import Image,ImageDraw,ImageFont
B=ImageFont.truetype(r"C:\Windows\Fonts\malgunbd.ttf",30); S=ImageFont.truetype(r"C:\Windows\Fonts\malgun.ttf",20); FF=imageio_ffmpeg.get_ffmpeg_exe()
PW,BAR,FH,MH,PAD=860,96,820,380,15
def main():
    ctx=moderngl.create_standalone_context(); ff,fm=mark.make(ctx,(PW,FH)),mark.make(ctx,(PW,MH)); F={m:mark.Face(ctx,m) for m in("v2.3","v3.0")}; lag=json.load(open("lag.json")); H=BAR+FH+MH
    for l in E.LINES:
        w=os.path.join(E.SHOTS,l+".wav"); r=wave.open(w); n=math.ceil(r.getnframes()/r.getframerate()*60); fr={m:F[m].frames(l) for m in F}
        out=os.path.join(E.SHOTS,f"f25b_mark_raw_v23_v30_{l}.mp4"); assert not os.path.exists(out)
        p=subprocess.Popen([FF,"-v","error","-n","-f","rawvideo","-pix_fmt","rgb24","-s",f"{2*PW}x{H}","-r","60","-i","-","-itsoffset",str(PAD/60),"-i",w,"-map","0:v","-map","1:a","-af",f"adelay={int(1000*PAD/60)}:all=1,apad","-t",str((n+2*PAD)/60),"-c:v","libx264","-preset","medium","-crf","17","-pix_fmt","yuv420p","-c:a","aac","-b:a","192k","-ar","48000","-movflags","+faststart",out][:14]+["-i",w]+["-map","0:v","-map","1:a","-af",f"adelay={int(1000*PAD/60)}:all=1,apad","-t",f"{(n+2*PAD)/60:.6f}","-c:v","libx264","-preset","medium","-crf","17","-pix_fmt","yuv420p","-c:a","aac","-b:a","192k","-ar","48000","-movflags","+faststart",out],stdin=subprocess.PIPE)
        last=None
        for i in range(-PAD,n+PAD):
            k=min(max(i,0),n-1)
            if k!=last:
                im=Image.new("RGB",(2*PW,H)); d=ImageDraw.Draw(im)
                for c,m in enumerate(F):
                    P=fr[m][min(k,len(fr[m])-1)]; im.paste(mark.shot(ctx,F[m],P,ff,(PW,FH),"face"),(c*PW,BAR)); im.paste(mark.shot(ctx,F[m],P,fm,(PW,MH),"mouth"),(c*PW,BAR+FH))
                    a=lag[l]["v2" if m=="v2.3" else "v3"]; d.text((c*PW+PW//2,28),f"A2F-3D {m} 원본 정점 (Mark)",font=B,anchor="mm",fill="white")
                    d.text((c*PW+PW//2,70),f"{l}  t={k/60:4.2f}s  립 틈 {max(0,a[min(k,len(a)-1)]):4.1f} mm  · 블렌드셰이프 변환 없음, 공식 설정, 60 fps",font=S,anchor="mm",fill=(185,185,185))
                d.line((PW,0,PW,H),fill="white",width=2); raw=im.tobytes(); last=k
            p.stdin.write(raw)
        p.stdin.close(); assert p.wait()==0; print(out,n,flush=True)
main()
