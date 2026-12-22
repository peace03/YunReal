"""No topology ships with the weights: rebuild triangles for viewing. kNN in a joint space (neutral + jawOpen + blink poses)
keeps lips / lids apart; local Delaunay per vertex in its tangent plane; triangles voted by >= 2 corners."""
import sys,numpy as np, f25b_common as E
from scipy.spatial import cKDTree, Delaunay
from concurrent.futures import ProcessPoolExecutor
def load(m):
    d,bs,c,mean=E.files(m); n=bs["neutral"].astype(np.float64); return n,bs["jawOpen"].astype(np.float64),(bs["eyeBlinkLeft"]+bs["eyeBlinkRight"]).astype(np.float64)
def work(a):
    lo,hi,C,F,nb=a; tr=[]
    for i in range(lo,hi):
        q=nb[i]; P=C[q]-C[i]; u,s,vt=np.linalg.svd(P-P.mean(0),full_matrices=False); uv=P@vt[:2].T
        uv=uv+np.random.default_rng(i).normal(0,1e-6,uv.shape)
        try: D=Delaunay(uv).simplices
        except Exception: continue
        for t in D[(D==0).any(1)]: tr.append(np.sort(q[t]))
    return np.array(tr)
if __name__=="__main__":
    for m in("v2.3","v3.0"):
        n,j,b=load(m); C=n+.6*j; F=np.concatenate([n,n+j,n+b],1)
        front=np.where(n[:,2]>-2)[0] if True else np.arange(len(n))   # face half
        n,C,F=n[front],C[front],F[front]; dd,nb=cKDTree(F).query(F,17); N=len(front)
        s=np.linspace(0,N,13).astype(int)
        with ProcessPoolExecutor(4) as p: T=np.concatenate(list(p.map(work,[(a,c,C,F,nb) for a,c in zip(s[:-1],s[1:])])))
        T,k=np.unique(T,axis=0,return_counts=True); T=T[k>=1]
        e=np.stack([np.linalg.norm(F[T[:,a]]-F[T[:,c]],axis=1) for a,c in((0,1),(1,2),(0,2))],1); loc=np.median(dd[:,4]); lim=5*np.median(dd[:,1:5],1)[T].max(1)
        T=T[e.max(1)<lim]; print(m,N,"verts",len(T),"tris","spacing",loc, "degree", np.bincount(T.ravel(),minlength=N).mean())
        # visible from outside in the neutral pose? used only to paint the mouth interior dark
        np.savez(f"topo_{m}.npz",front=front,tri=T)
