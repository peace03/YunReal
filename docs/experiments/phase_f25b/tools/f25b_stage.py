"""Loss per stage: network vertices -> 52 blendshapes on the same Mark mesh (solver loss) -> our mesh (transfer loss)."""
import json,numpy as np,f25b_common as E
A=E.A; M=json.load(open("measure.json")); o={}
for m,vs,key in(("v2.3",("v23_raw","v23_off"),"v23"),("v3.0",("v30_60_raw","v30_off"),"v30")):
    data,bs,cfg,mean=E.files(m); mk=bs["frontalMask"]; cols=(mk[:,None].astype(int)*3+np.arange(3)).ravel(); D=np.stack([bs[c].reshape(-1)[cols] for c in A.ARKIT],1); n0=bs["neutral"].reshape(-1)[cols]; J=bs["jawOpen"].reshape(-1)[cols]
    P=n0.reshape(-1,3); L=(np.abs(P[:,1]-(152.6))<3)&(np.abs(P[:,0]+.3)<3.2)&(P[:,2]>3.5)
    for l in E.LINES:
        d,f=E.full(l,m); g=A.animate(E.args(l,m),cfg,data,mean,cols,np.array(d[:,cols]),1/f)[::round(f/30)]; a,full=A.lip_aperture(J,n0,g); r=dict()
        for v in vs:
            w=np.load(f"w/{l}.{v}.npy"); h=n0+w@D.T; b,_=A.lip_aperture(J,n0,h); e=np.linalg.norm((h-g).reshape(len(g),-1,3)[:,L],axis=2)
            r[v]=dict(solver_aperture_mae_mm=round(10*float(np.abs(np.maximum(a,0)-np.maximum(b,0)).mean()),2),solver_mouth_vertex_rms_mm=round(10*float(np.sqrt((e**2).mean())),2))
        r["our_mesh_before_mm"]=M[key][l]["mae_closed0"]; fk="v23_fit" if key=="v23" else "v30_60_fit"; r["our_mesh_after_mm"]=M[fk][l]["mae_closed0"]; r["our_mesh_raw_mm"]=M[key+"_raw"][l]["mae_closed0"]; r["our_mesh_off_mm"]=M[key+"_off"][l]["mae_closed0"]
        r["source_aperture_mm_mean"]=round(10*float(np.maximum(a,0).mean()),2); r["source_speed_mm_per_frame"]=round(10*float(np.abs(np.diff(np.maximum(a,0))).mean()),2); r["closed_frames_pct"]=round(100*float((a<=.05).mean()),1); o[f"{m} {l}"]=r; print(m,l,r)
json.dump(o,open("stage.json","w"),indent=1)
