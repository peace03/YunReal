"""New portraits of the same invented person from directions the inputs lack, steered by the current reconstruction.

usage: python more_views.py guides <refined .npz> <folder> <yaw,yaw,...>
       python more_views.py draw <FLUX.2-klein-4B folder> <jobs.json>
`guides` renders clay heads (guide_<yaw>.png) that fix pose, framing and proportions. `draw` runs FLUX.2-klein-4B (Apache-2.0)
locally: jobs.json = [{"out", "prompt", "seed", "refs": [first portrait, guide]}]. Pictures stay on this computer.
"""
import gc
import json
import os
import sys
import time

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


def guides(path, out, yaws):
    import cameras
    import clay
    import torch
    from scipy.spatial.transform import Rotation
    d = np.load(path)
    front = d["cams"][0].copy()
    for yaw in (float(y) for y in yaws.split(",")):
        c = front.copy()
        turn = Rotation.from_euler("yxz", [np.radians(yaw), np.radians(3), 0])
        c[:3] = turn.as_rotvec()
        r = (cameras.FLIP @ cameras.rotation(torch.tensor(c[:3], dtype=torch.float64).cuda())).cpu().numpy()
        middle = np.array([0.0, d["x"][:, 1].max() - 0.155, 0.02])  # between the ears stays where it is in a portrait
        c[3:6] = np.array([0.0, -0.045, front[5]]) - r @ middle
        picture = clay.shade(d["x"], d["tris"], c, [0, 0, 1, 1], 1024, 1024, d["eyes"])[0]
        Image.fromarray((picture * 255).astype("u1")).save(f"{out}/guide_{yaw:+.0f}.png")


def draw(model, jobs):
    import torch
    from diffusers import Flux2KleinPipeline
    jobs = json.load(open(jobs, encoding="utf-8"))
    pipe = Flux2KleinPipeline.from_pretrained(model, torch_dtype=torch.bfloat16, local_files_only=True)
    pipe.text_encoder.to("cuda")
    texts = {}
    with torch.no_grad():
        for p in {j["prompt"] for j in jobs}:
            texts[p] = pipe.encode_prompt(prompt=p, device="cuda")[0].cpu()
    pipe.text_encoder = None
    gc.collect()
    torch.cuda.empty_cache()
    # The transformer alone (7.75 GB) does not fit in 8 GB: its blocks visit the GPU one after the other.
    pipe.transformer.enable_group_offload(onload_device=torch.device("cuda"), offload_device=torch.device("cpu"), offload_type="block_level", num_blocks_per_group=1, use_stream=True)
    pipe.vae.to("cuda")
    for j in jobs:
        start = time.time()
        refs = [Image.open(r).convert("RGB") for r in j["refs"]]
        picture = pipe(image=refs, prompt_embeds=texts[j["prompt"]].to("cuda"), height=j.get("h", 1024), width=j.get("w", 1024), guidance_scale=1.0,
                       num_inference_steps=j.get("steps", 4), generator=torch.Generator("cuda").manual_seed(j["seed"])).images[0]
        picture.save(j["out"])
        print(j["out"], "%.1f s" % (time.time() - start), flush=True)


if __name__ == "__main__":
    {"guides": guides, "draw": draw}[sys.argv[1]](*sys.argv[2:])
