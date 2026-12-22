import json,wave,numpy as np, f25b_common as E
A=E.A; out={}
def curve(l,m,fps):
    data,bs,cfg,mean=E.files(m); mk=bs["frontalMask"]; cols=(mk[:,None].astype(int)*3+np.arange(3)).ravel()
    d,f=E.full(l,m,fps); g=A.animate(E.args(l,m),cfg,data,mean,cols,np.array(d[:,cols]),1/f)
    return 10*A.lip_aperture(bs["jawOpen"].reshape(-1)[cols],bs["neutral"].reshape(-1)[cols],g)[0]
def xc(a,b,K=12):
    r=[]
    for k in range(-K,K+1):  # k>0: b lags a by k
        x=a[K:len(a)-K]; y=b[K+k:len(b)-K+k]; r.append(np.corrcoef(x,y)[0,1])
    i=int(np.argmax(r)); 
    return i-K, round(r[i],3), round(r[K],3)
for l in E.LINES:
    v2,v3=curve(l,"v2.3",60),curve(l,"v3.0",30); n=min(len(v2),len(v3)); v2,v3=v2[:n],v3[:n]
    pcm,sr=A.read_wav(E.args(l,"v2.3").wav); t=np.arange(n)/60
    env=np.array([np.sqrt(np.mean(pcm[max(0,int((x-.016)*sr)):int((x+.016)*sr)+1]**2)+1e-10) if x*sr<len(pcm) else 1e-5 for x in t]); env=20*np.log10(env); env=np.maximum(env,env.max()-35)
    pp=[s for s in json.load(open(l+".spans.json")) if s["viseme"]=="PP"]
    print(l,"v3 vs v2 lag@60",xc(v2,v3),"| vs loudness: v2",xc(env,v2),"v3",xc(env,v3))
    cl=[]
    for s in pp:
        c=.5*(s["start_s"]+s["end_s"]); k=np.abs(t-c)<.1
        i2,i3=np.where(k)[0][np.argmin(v2[k])],np.where(k)[0][np.argmin(v3[k])]; cl.append((round(c,3),round(1e3*(t[i2]-c)),round(1e3*(t[i3]-c)),round(v2[i2],1),round(v3[i3],1)))
    print("   PP centre s, v2/v3 minimum offset ms, min aperture mm",cl)
    row={}
    for nm,v in(("v2",v2),("v3",v3)):
        for d in range(0,4): row[f"{nm}+{d}"]=(sum(np.interp(.5*(s["start_s"]+s["end_s"])-d/60,t,v)<1.5 for s in pp),len(pp))
    print("   closed (<1.5 mm) at PP centre by delay@60:",row); out[l]=dict(v2=v2.round(2).tolist(),v3=v3.round(2).tolist(),pp=cl)
json.dump(out,open("lag.json","w"),default=float)
