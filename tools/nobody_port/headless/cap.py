"""Headless Edge capture of the public demo's WebGPU stream (all code stays inside the browser sandbox).
Usage: python cap.py <out_dir> <plan.json>"""
import asyncio, base64, json, os, subprocess, sys, time, urllib.request, websockets
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hidden_edge import HiddenEdge
assert os.path.isabs(sys.argv[1]), "absolute output path required"
out, plan = sys.argv[1], json.load(open(sys.argv[2], encoding="utf-8")); os.makedirs(out, exist_ok=True)
hook = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "hook.js"), encoding="utf-8").read()
port = 9378
edge = HiddenEdge(port, ["--enable-unsafe-webgpu", "--force-high-performance-gpu"])
owner_windows = set()
async def main():
    for _ in range(60):
        try: tabs = json.load(urllib.request.urlopen(f"http://127.0.0.1:{port}/json")); break
        except Exception: await asyncio.sleep(.25)
    ws = await websockets.connect([t for t in tabs if t["type"] == "page"][0]["webSocketDebuggerUrl"], max_size=1 << 29)
    wait, workers, logs, n = {}, [], [], 0
    async def call(m, sid=None, **a):
        nonlocal n; n += 1; f = asyncio.get_event_loop().create_future(); wait[n] = f
        await ws.send(json.dumps({"id": n, "method": m, "params": a, **({"sessionId": sid} if sid else {})})); return await asyncio.wait_for(f, 300)
    async def attached(r):
        s, info = r["sessionId"], r["targetInfo"]
        if info["type"] == "worker":
            workers.append(s); await call("Runtime.enable", s)
            r = await call("Runtime.evaluate", s, expression="self.addEventListener('message',()=>{if(self.__cap||typeof GPUDevice==='undefined')return;" + hook.strip() + "});1")
            if "exceptionDetails" in r: print("hook", r["exceptionDetails"])
        await call("Runtime.runIfWaitingForDebugger", s)
    async def pump():
        async for m in ws:
            r = json.loads(m)
            if "id" in r:
                f = wait.pop(r["id"], None)
                if f and not f.done(): f.set_result(r.get("result", r))
            elif r["method"] == "Target.attachedToTarget": asyncio.ensure_future(attached(r["params"]))
            elif r["method"] == "Runtime.consoleAPICalled": logs.append(" ".join(str(x.get("value", x.get("description"))) for x in r["params"]["args"])[:600])
            elif r["method"] == "Runtime.exceptionThrown": logs.append("EXC " + str(r["params"]["exceptionDetails"].get("exception", {}).get("description"))[:600])
    asyncio.ensure_future(pump())
    async def ev(js, sid=None):
        r = await call("Runtime.evaluate", sid, expression=js, awaitPromise=True, returnByValue=True)
        return {"error": str(r["exceptionDetails"].get("exception", {}).get("description", r))[:500]} if "exceptionDetails" in r else r.get("result", {}).get("value", None)
    await call("Runtime.enable"); await call("Page.enable")
    await call("Target.setAutoAttach", autoAttach=True, waitForDebuggerOnStart=True, flatten=True)
    await call("Emulation.setDeviceMetricsOverride", width=1920, height=1080, deviceScaleFactor=1, mobile=False)
    t0 = time.time(); W = None
    async def scene():
        nonlocal W
        if not W:
            for s in workers:
                if await ev("self.__cap&&self.__cap.dev?1:0", s) == 1: W = s
        return W
    async def big(expr, path):
        s = await scene(); L = await ev(expr, s)
        if not isinstance(L, int): print("read fail", expr, L); return
        with open(path, "wb") as f:
            for a in range(0, L, 9 << 20):
                f.write(base64.b64decode(await ev(f"__cap.b64({a},{min(L, a + (9 << 20))})", s)))
    async def text(expr, path):
        s = await scene(); L = await ev(expr, s); t = ""
        for a in range(0, L, 1 << 23): t += await ev(f"__cap.str.slice({a},{a + (1 << 23)})", s)
        open(path, "w", encoding="utf-8").write(t); print(os.path.basename(path), L)
    for s in plan:
        op = s[0]; owner_windows.update(edge.windows())
        if op == "goto": await call("Page.navigate", url=s[1])
        elif op == "sleep": await asyncio.sleep(s[1])
        elif op == "wait":
            while time.time() - t0 < s[2]:
                if (await ev(s[1])) is True: break
                await asyncio.sleep(1)
            print("wait done", round(time.time() - t0, 1), await ev(s[1]))
        elif op == "eval": print("eval", json.dumps(await ev(s[1]), ensure_ascii=False)[:s[2] if len(s) > 2 else 3000])
        elif op == "weval": print("weval", json.dumps(await ev(s[1], await scene()), ensure_ascii=False)[:s[2] if len(s) > 2 else 3000])
        elif op == "wheel":
            for _ in range(s[4]): await call("Input.dispatchMouseEvent", type="mouseWheel", x=s[1], y=s[2], deltaX=0, deltaY=s[3]); await asyncio.sleep(.12)
        elif op == "shot":
            r = await call("Page.captureScreenshot", format="png"); open(os.path.join(out, s[1] + ".png"), "wb").write(base64.b64decode(r["data"])); print("shot", s[1], round(time.time() - t0, 1))
        elif op == "meta": await text("__cap.meta()", os.path.join(out, "meta.json")); await text("__cap.logs()", os.path.join(out, "log.json"))
        elif op == "data":
            os.makedirs(os.path.join(out, "data"), exist_ok=True)
            for i in range(await ev("__cap.data.length", await scene())):
                await big(f"__cap.useData({i})", os.path.join(out, "data", f"{i}.bin"))
        elif op == "read":  # list of [id, mip]
            os.makedirs(os.path.join(out, "res"), exist_ok=True)
            for i, m in json.load(open(s[1])): await big(f"__cap.read({i},{m})", os.path.join(out, "res", f"{i}_{m}.bin"))
        elif op == "png":
            r = await ev(s[2]); 
            if isinstance(r, str): open(os.path.join(out, s[1] + ".png"), "wb").write(base64.b64decode(r.split(",")[-1])); print("png", s[1])
            else: print("png fail", r)
        elif op == "stop":  # wait for a file so later steps can be planned while the page stays open
            open(os.path.join(out, "ready"), "w").close()
            while not os.path.exists(s[1]): await asyncio.sleep(1)
            plan.extend(json.load(open(s[1], encoding="utf-8"))); os.remove(s[1])
        sys.stdout.flush()
    for l in logs[-25:]: print("log:", l)
    sys.stdout.flush(); await call("Browser.close")
try: asyncio.run(main())
finally:
    owner_windows |= set(edge.windows()); edge.close(); print("windows on owner desktop:", owner_windows, "profile removed:", not os.path.exists(edge.profile))
