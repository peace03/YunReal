import json,sys,os
from concurrent.futures import ProcessPoolExecutor
import numpy as np, f25b_common as E
A=E.A; J,C=A.ARKIT.index("jawOpen"),A.ARKIT.index("mouthClose")
if not os.path.exists("gap_basis.json"):  # lip gap per channel of the engine face: shapes.bin = YR_F2A_DUMP_SHAPES of yr_coro_facial_tests
    sys.path.insert(0,os.path.join(E.REPO,"docs","experiments","phase_f2a","tools")); from compare_lipsync import gap_basis,load_shapes
    json.dump({c:round(float(x)*1000,3) for c,x in zip(A.ARKIT,gap_basis(*load_shapes("shapes.bin")))},open("gap_basis.json","w"))
gb=json.load(open("gap_basis.json")); G=np.array([gb.get(c,0) for c in A.ARKIT]); G0=.45
B=os.path.join(E.TMP,"gap_basis.json")
V={"v23":("v2.3",{}),"v23_raw":("v2.3",dict(mouth_close="raw")),"v23_off":("v2.3",dict(mouth_close="off")),"v23_fit":("v2.3",dict(mouth_close="fit",gap_basis=B)),
"v30":("v3.0",{}),"v30_raw":("v3.0",dict(mouth_close="raw")),"v30_off":("v3.0",dict(mouth_close="off")),"v30_fit":("v3.0",dict(mouth_close="fit",gap_basis=B)),
"v30_60":("v3.0",dict(solve_rate="network")),"v30_60_raw":("v3.0",dict(solve_rate="network",mouth_close="raw")),"v30_60_fit":("v3.0",dict(solve_rate="network",mouth_close="fit",gap_basis=B)),
"v30_60_fit_lf1.2":("v3.0",dict(solve_rate="network",mouth_close="fit",gap_basis=B,lower_face_strength=1.2)),
"v30_60_fit_lf1.3":("v3.0",dict(solve_rate="network",mouth_close="fit",gap_basis=B,lower_face_strength=1.3)),
"v30_60_fit_lf1.4":("v3.0",dict(solve_rate="network",mouth_close="fit",gap_basis=B,lower_face_strength=1.4)),
"v30_60_retarget_lf1.4":("v3.0",dict(solve_rate="network",lower_face_strength=1.4))}
def apo(l,m,lf):
    data,bs,cfg,mean=E.files(m); mk=bs["frontalMask"]; cols=(mk[:,None].astype(int)*3+np.arange(3)).ravel()
    d,f=E.full(l,m); g=A.animate(E.args(l,m,lower_face_strength=lf),cfg,data,mean,cols,np.array(d[:,cols]),1/f)
    a,full=A.lip_aperture(bs["jawOpen"].reshape(-1)[cols],bs["neutral"].reshape(-1)[cols],g[::round(f/30)]); return a*10,full*10
def r(a,b): return float(np.corrcoef(a,b)[0,1])
def closure(g,sp,fps=30.):
    c=[];s=[];n=len(g)-1
    for x in sp:
        if x["viseme"]!="PP": continue
        c.append(g[min(n,round(.5*(x["start_s"]+x["end_s"])*fps))]<2.0); a,b=int(x["start_s"]*fps)-1,int(np.ceil(x["end_s"]*fps))+1
        s.append(g[max(0,a):min(n,b)+1].min()<2.0)
    return [int(sum(c)),int(sum(s)),len(c)]
def job(t):
    l,v=t; m,kw=V[v]; o=E.variant(l,m,**kw); w=o["weights"]; op=np.array(o["report"]["lips"]["opening"])
    os.makedirs("w",exist_ok=True); np.save(f"w/{l}.{v}.npy",w)
    g=G0+w@G; src=op*G[J]; sg=G0+np.maximum(op,0)*G[J]   # sg: target gap with a closed (not crossed) neutral
    ap,full=apo(l,m,kw.get("lower_face_strength")); sg=G0+np.maximum(ap,0)/full*G[J]
    sp=json.load(open(l+".spans.json"))
    return l,v,dict(mae_f25=round(float(np.abs(g-src).mean()),2),mae_closed0=round(float(np.abs(g-sg).mean()),2),r=round(r(g,src),3),r_ap=round(r(g,sg),3),ap=ap.round(2).tolist(),full=full,jaw=round(float(w[:,J].mean()),3),min=round(float(g.min()),2),neg=int((g<0).sum()),
      neg1=int((g<-1).sum()),mean=round(float(g.mean()),2),max=round(float(g.max()),2),n=len(g),pp=closure(g,sp),pp_src=closure(sg,sp),mc=round(float(w[:,C].mean()),3),g=g.round(3).tolist(),src=src.round(3).tolist(),lips={k:v for k,v in o["report"]["lips"].items() if k!="opening"})
if __name__=="__main__":
    with ProcessPoolExecutor(5) as p: R=list(p.map(job,[(l,v) for l in E.LINES for v in V]))
    out={}
    for l,v,d in R: out.setdefault(v,{})[l]=d
    json.dump(out,open("measure.json","w"))
    for v in V:
        x=list(out[v].values()); print(f"{v:22s}","mae",[a["mae_f25"] for a in x],"MAE_ap",[a["mae_closed0"] for a in x],"r",[a["r"] for a in x],"r_ap",[a["r_ap"] for a in x],"min",[a["min"] for a in x],"neg/<-1",[(a["neg"],a["neg1"]) for a in x],"PP",np.sum([a["pp"] for a in x],0).tolist(),"src",np.sum([a["pp_src"] for a in x],0).tolist(),"mean",[a["mean"] for a in x],"max",[a["max"] for a in x])
    for m in("v23","v30"): print(out[m]["l1_neutral"]["lips"])
