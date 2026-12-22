import json,os,numpy as np,f25b_common as E
A=E.A; d=os.path.join(E.REPO,"build","yr231"); up=[i for i,c in enumerate(A.ARKIT) if c.startswith(("eye","brow"))]
for l in E.LINES:
    v2=np.load(f"w/{l}.v23.npy")
    for v in ("v23","v23_fit","v30","v30_60_fit","v30_60_fit_lf1.2","v30_60_fit_lf1.4","v30_60_raw"):
        w=np.load(f"w/{l}.{v}.npy"); n=min(len(w),len(v2)); w=w[:n].copy(); w[:,up]=v2[:n][:,up]
        json.dump(A.to_clip(w,30.,f"{l}_{v}","item231",f"{l}.wav",{}),open(f"{d}/{l}.{v}.yfacial.json","w"))
        J=A.ARKIT.index("jawOpen"); print(l,v,"jaw mean",w[:,J].mean().round(3),"2nd-diff jaw",np.abs(np.diff(w[:,J],2)).mean().round(4),"close",np.abs(np.diff(w[:,J+1],2)).mean().round(4))
