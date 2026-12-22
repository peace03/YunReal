"""Raw network vertices (after the official skin animator, no blendshape solve) on the Mark meshes."""
import sys, os, numpy as np, f25b_common as E, moderngl
from scipy.spatial import cKDTree
A=E.A
VS="#version 330\nuniform mat4 M; in vec3 p; in vec3 n; in vec2 a; out vec3 P; out vec3 N; out vec2 c; void main(){P=p;N=n;c=a;gl_Position=M*vec4(p,1);}"
FS="""#version 330
uniform vec3 eye; in vec3 P; in vec3 N; in vec2 c; out vec4 o;
void main(){ vec3 n=normalize(N), v=normalize(eye-P); if(dot(n,v)<0.0) n=-n;
 vec3 k=normalize(vec3(0.45,0.55,0.8)), f=normalize(vec3(-0.8,0.1,0.5));
 float d=pow(max(dot(n,k)*0.5+0.5,0.0),2.2)*1.0+0.28*max(dot(n,f),0.0)+0.05;
 float s=pow(max(dot(n,normalize(k+v)),0.0),28.0)*0.16;
 vec3 skin=vec3(0.80,0.62,0.52), mouth=vec3(0.10,0.02,0.02), lid=vec3(0.72,0.72,0.74);
 vec3 col=mix(skin*d+s, mouth*(0.4+d), c.x); col=mix(col, lid*(0.35+0.5*d), c.y); o=vec4(pow(col,vec3(1.0/1.6)),1);}"""
def persp(fov,asp,n,f):
    t=1/np.tan(np.radians(fov)/2); return np.array([[t/asp,0,0,0],[0,t,0,0],[0,0,(f+n)/(n-f),2*f*n/(n-f)],[0,0,-1,0]],np.float32)
def look(e,c):
    z=(e-c)/np.linalg.norm(e-c); x=np.cross([0,1,0],z); x/=np.linalg.norm(x); y=np.cross(z,x); m=np.eye(4,dtype=np.float32); m[:3,:3]=[x,y,z]; m[:3,3]=-m[:3,:3]@e; return m
class Face:
    def __init__(s,ctx,m):
        s.ctx,s.m=ctx,m; s.data,s.bs,s.cfg,s.mean=E.files(m); z=np.load(f"topo_{m}.npz"); s.front,s.tri=z["front"],z["tri"].astype(np.int64)
        s.cols=(s.front[:,None]*3+np.arange(3)).ravel(); n=s.bs["neutral"][s.front].astype(float); s.n=n; j=s.bs["jawOpen"][s.front]
        s._orient(n+.6*j)
        mk=s.bs["frontalMask"]; q=s.bs["neutral"][mk]; J=s.bs["jawOpen"][mk]; pr=cKDTree(q).query_pairs(.35,output_type="ndarray"); lp=q[np.unique(pr[np.abs(J[pr[:,0],1]-J[pr[:,1],1])>1.2])]
        s.mouth=np.array([.5*(lp[:,0].min()+lp[:,0].max()),np.median(lp[:,1]),np.percentile(lp[:,2],90)])
        s.vao=None; s.paint=np.zeros((len(n),2),np.float32); s.paint=s._interior()
    def _orient(s,C):
        from scipy.sparse import coo_matrix
        from scipy.sparse.csgraph import minimum_spanning_tree, breadth_first_order, connected_components
        T=s.tri; _,nb=cKDTree(np.concatenate([C,s.n],1)).query(np.concatenate([C,s.n],1),13); P=C[nb]-C[nb].mean(1,keepdims=True)
        N=np.linalg.svd(P,full_matrices=False)[2][:,2]; e=np.concatenate([T[:,[0,1]],T[:,[1,2]],T[:,[0,2]]]); e=np.unique(np.sort(e,1),axis=0)
        w=1.0001-np.abs((N[e[:,0]]*N[e[:,1]]).sum(1)); G=coo_matrix((w,(e[:,0],e[:,1])),shape=(len(C),)*2).tocsr(); M=minimum_spanning_tree(G); M=M+M.T
        nc,lab=connected_components(M,directed=False)
        for c in range(nc):
            idx=np.where(lab==c)[0]; r=idx[np.argmax(C[idx,2])]; o,pr=breadth_first_order(M,r,directed=False)
            if N[r,2]<0: N[r]*=-1
            for v in o[1:]:
                if N[v]@N[pr[v]]<0: N[v]*=-1
        fn=np.cross(C[T[:,1]]-C[T[:,0]],C[T[:,2]]-C[T[:,0]]); f=(fn*N[T].sum(1)).sum(1)<0; T=T.copy(); T[f]=T[f][:,[0,2,1]]; s.tri=T
    def _interior(s):
        eps=.12; vis=np.zeros(len(s.n),bool); c=s.mouth.copy()
        for ax in (-50,-25,0,25,50):
            for ay in (-35,0,35):
                a,b=np.radians(ax),np.radians(ay); d=np.array([np.sin(a)*np.cos(b),np.sin(b),np.cos(a)*np.cos(b)]); x=np.cross([0,1,0],d); x/=np.linalg.norm(x); y=np.cross(d,x)
                U,V,D=(s.n-c)@x,(s.n-c)@y,(s.n-c)@d; h=.06; W=600
                tr=np.stack([U,V,D],1)[s.tri]; w=np.random.default_rng(0).dirichlet([1,1,1],60); w[:3]=np.eye(3)
                S=np.einsum("kc,tcd->tkd",w,tr).reshape(-1,3); I=np.clip((S[:,:2]/h+W/2).astype(int),0,W-1); buf=np.full(W*W,-1e9); np.maximum.at(buf,I[:,1]*W+I[:,0],S[:,2])
                I=np.clip((np.stack([U,V],1)/h+W/2).astype(int),0,W-1); vis|=D>buf[I[:,1]*W+I[:,0]]-eps
        hid=(~vis).astype(float)
        for _ in range(2):
            a=np.zeros(len(hid)); k=np.zeros(len(hid)); 
            for i in range(3): np.add.at(a,s.tri[:,i],hid[s.tri].mean(1)); np.add.at(k,s.tri[:,i],1)
            hid=a/np.maximum(k,1)
        hid=np.clip(hid*1.6-.3,0,1); r=np.abs(s.n-s.mouth); m=(r[:,1]<3.6)&(r[:,0]<4)&(s.n[:,1]<s.mouth[1]+1.6); e=s.n[:,1]>s.mouth[1]+4.5
        return np.stack([np.where(m,hid,0),np.where(e,hid,0)],1).astype(np.float32)
    def frames(s,l,lf=None):
        fps=60; d,f=E.full(l,s.m,60 if s.m=="v2.3" else 30); return A.animate(E.args(l,s.m,lower_face_strength=lf),s.cfg,s.data,s.mean,s.cols,np.array(d[:,s.cols]),1/60).reshape(len(d),-1,3)
    def draw(s,P,fbo,size,view):
        if s.vao is None:
            s.prog=s.ctx.program(vertex_shader=VS,fragment_shader=FS); s.vb=s.ctx.buffer(reserve=len(P)*24,dynamic=True); s.pb=s.ctx.buffer(s.paint.tobytes()); s.ib=s.ctx.buffer(s.tri.astype(np.int32).tobytes())
            s.vao=s.ctx.vertex_array(s.prog,[(s.vb,"3f 3f","p","n"),(s.pb,"2f","a")],s.ib)
        P=P.astype(np.float32); T=s.tri; fn=np.cross(P[T[:,1]]-P[T[:,0]],P[T[:,2]]-P[T[:,0]]); N=np.stack([sum(np.bincount(T[:,i],fn[:,c],len(P)) for i in range(3)) for c in range(3)],1).astype(np.float32)
        s.vb.write(np.concatenate([P,N],1).astype(np.float32).tobytes())
        c=s.mouth+np.array([0,4.2,-2]) if view=="face" else s.mouth+np.array([0,0,-1.]); dist,fov=(62,22) if view=="face" else (40,11.5); yaw=np.radians(0 if view=="face" else 0)
        e=c+dist*np.array([np.sin(yaw),0.0,np.cos(yaw)]); M=persp(fov,size[0]/size[1],10,200)@look(e,c)
        fbo.use(); s.ctx.enable(moderngl.DEPTH_TEST); s.ctx.clear(.09,.10,.12); s.prog["M"].write(M.T.astype(np.float32).tobytes()); s.prog["eye"].value=tuple(e); s.vao.render()
def make(ctx,size):
    return ctx.framebuffer([ctx.renderbuffer(size,3,samples=4)],ctx.depth_renderbuffer(size,samples=4)),ctx.framebuffer([ctx.renderbuffer(size,3)])
def shot(ctx,F,P,fb,size,view):
    from PIL import Image
    F.draw(P,fb[0],size,view); ctx.copy_framebuffer(fb[1],fb[0]); return Image.frombytes("RGB",size,fb[1].read(components=3,alignment=1)).transpose(Image.FLIP_TOP_BOTTOM)
if __name__=="__main__":
    from PIL import Image
    ctx=moderngl.create_standalone_context(); sf,sm=(700,840),(700,300); ff,fm=make(ctx,sf),make(ctx,sm); W=Image.new("RGB",(700*4,1140)); x=0
    for m in("v2.3","v3.0"):
        F=Face(ctx,m); fr=F.frames("l1_neutral")
        for i in (36,58): W.paste(shot(ctx,F,fr[i],ff,sf,"face"),(x,0)); W.paste(shot(ctx,F,fr[i],fm,sm,"mouth"),(x,840)); x+=700
    W.save("mark_test.png"); print("ok")
