import os
os.chdir(os.environ["YR_F25B_WORK"])
import glob,re,subprocess,wave,numpy as np,imageio_ffmpeg,json,os
FF=imageio_ffmpeg.get_ffmpeg_exe(); S=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_f2b_shots"); o={}
for f in sorted(glob.glob(S+r"\f25b_*.mp4")):
    l=next(x for x in("l1_neutral","l2_joy","l3_fear") if x in f); r=wave.open(f"{S}\\{l}.wav"); sr=r.getframerate(); a=np.frombuffer(r.readframes(r.getnframes()),"<i2").astype(float)
    b=np.frombuffer(subprocess.run([FF,"-v","error","-i",f,"-f","s16le","-ac","1","-ar",str(sr),"-"],capture_output=True,check=True).stdout,"<i2").astype(float)
    n=2**18; x=np.fft.irfft(np.fft.rfft(b,n)*np.conj(np.fft.rfft(a,n)),n); k=int(np.argmax(x)); i=subprocess.run([FF,"-hide_banner","-i",f,"-map","0:v","-f","null","-"],capture_output=True,text=True,errors="replace").stderr
    st=[re.sub(r"\s+"," ",q)[:110] for q in i.splitlines() if "Stream #0" in q and ("h264" in q or "aac" in q)][:2]; pad=250 if "mark" in f else 8000/30
    o[os.path.basename(f)]=dict(audio_offset_error_ms=round(1000*k/sr-pad,2),frames=int(re.findall(r"frame=\s*(\d+)",i)[-1]),streams=st,bytes=os.path.getsize(f)); print(os.path.basename(f),o[os.path.basename(f)])
json.dump(o,open("verify.json","w"),indent=1)
