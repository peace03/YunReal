#!/usr/bin/env python3
"""Offline text-to-full-body-motion generator for YunReal pack:motion (Phase H-c).

Runs frozen NVIDIA Kimodo-SOMA-RP-v1.2 (somaskel77 output) strictly offline from the local
YunReal model cache (%YR_MODEL_CACHE% or %LOCALAPPDATA%/YunReal/models/kimodo-soma-rp-v1.2).

Guardrails:
  - Always sets HF_HUB_DISABLE_IMPLICIT_TOKEN=1 and HF_HUB_OFFLINE=1.
  - Never reads/prints/uses any Hugging Face token, never bypasses gated repos.
  - The only text encoder is Kimodo's official one: Meta-Llama-3-8B-Instruct + McGill-NLP LLM2Vec,
    on TEXT_ENCODER_DEVICE (default: cpu) so 8 GB GPUs keep VRAM for diffusion. The gated Llama
    weights are fetched separately by fetch_text_encoder.py after the owner accepted Meta's terms.
  - Prompt embeddings are cached (embed_cache.py); a cached prompt needs no text encoder at all.
"""
from __future__ import annotations

import argparse
import gc
import json
import os
import sys
import time
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))  # embed_cache also under `python -P`
import embed_cache  # noqa: E402

LLAMA3_REPO = "meta-llama/Meta-Llama-3-8B-Instruct"
LLAMA3_REVISION = "8afb486c1db24fe5011ec46dfbe5b5dccdb575c2"
LLAMA3_CONSENT_URL = "https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct"
MNTP_REVISION = "31474e395ada192e8ed1586db6be79fb3b70c9c0"
SUPERVISED_REVISION = "baa8ebf04a1c2500e61288e7dad65e8ae42601a7"
KIMODO_COMMIT = "0c967d388652f7c70ed26ee4bbedc674e378d522"


def _go_offline() -> None:
    """Hard guardrail for generation: anonymous and offline. Must run before transformers is imported.

    Not at module level: fetch_text_encoder.py imports the pins from here and needs the network and login.
    """
    os.environ["HF_HUB_DISABLE_IMPLICIT_TOKEN"] = "1"
    os.environ["HF_HUB_OFFLINE"] = "1"
    os.environ["TRANSFORMERS_OFFLINE"] = "1"


def default_pack_dir() -> Path:
    cache = os.environ.get("YR_MODEL_CACHE")
    if cache:
        return Path(cache) / "kimodo-soma-rp-v1.2"
    local = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~")
    return Path(local) / "YunReal" / "models" / "kimodo-soma-rp-v1.2"


def _rss_mb() -> float:
    try:
        import psutil

        return psutil.Process(os.getpid()).memory_info().rss / (1024.0 * 1024.0)
    except Exception:
        return 0.0


def _peak_memory_mb() -> dict[str, float]:
    """Process high-water marks. Windows tracks them itself; elsewhere only the current RSS is known."""
    try:
        import psutil

        info = psutil.Process(os.getpid()).memory_info()
        rss = getattr(info, "peak_wset", info.rss)
        commit = getattr(info, "peak_pagefile", info.vms)
        return {"peak_rss": round(rss / 1048576.0, 1), "peak_commit": round(commit / 1048576.0, 1)}
    except Exception:
        return {"peak_rss": 0.0, "peak_commit": 0.0}


def encoder_settings(quant: str) -> dict[str, Any]:
    """Everything that changes a prompt embedding (the cache key besides the prompt itself)."""
    return {
        "llama": [LLAMA3_REPO, LLAMA3_REVISION],
        "mntp": MNTP_REVISION,
        "supervised": SUPERVISED_REVISION,
        "kimodo": KIMODO_COMMIT,
        "dtype": "bfloat16",
        "quant": quant,
    }


def _local_mntp_dir(pack_dir: Path, llama_dir: Path) -> Path:
    """Copy of the MNTP adapter whose base model points at the local Llama folder.

    The published adapter_config.json names the Hub id, which cannot resolve offline. Downloaded files
    stay untouched (their SHA-256 is pinned); the weights are hard-linked, not duplicated.
    """
    src = pack_dir / "llm2vec_mntp"
    dst = pack_dir / "text_encoders" / "mntp_local"
    dst.mkdir(parents=True, exist_ok=True)
    for f in src.iterdir():
        if f.suffix not in (".json", ".safetensors"):
            continue
        out = dst / f.name
        if f.name in ("adapter_config.json", "config.json"):
            data = json.loads(f.read_text(encoding="utf-8"))
            if f.name == "adapter_config.json":
                data["base_model_name_or_path"] = str(llama_dir)
            data.pop("auto_map", None)  # names remote Python in the Hub repo; Kimodo's own class is used
            out.write_text(json.dumps(data), encoding="utf-8")
        elif not out.exists() or out.stat().st_size != f.stat().st_size:
            out.unlink(missing_ok=True)
            os.link(f, out)
    return dst


def _require_encoder_files(pack_dir: Path, llama_dir: Path) -> None:
    if not (llama_dir / "config.json").is_file() or not (llama_dir / "model.safetensors.index.json").is_file():
        raise RuntimeError(
            f"Meta-Llama-3-8B-Instruct is not at {llama_dir}. It is gated by Meta:\n  {LLAMA3_CONSENT_URL}\n"
            "Accept the terms there with your own account, then run packs/motion/tools/fetch_text_encoder.py. "
            "Mirrors and re-uploads are not supported."
        )
    for name in ("llm2vec_mntp", "llm2vec_mntp_supervised"):
        if not (pack_dir / name / "adapter_model.safetensors").is_file():
            raise RuntimeError(f"Missing {pack_dir / name}. Run `yunreal setup --packs motion` first.")


def _build_llm2vec_encoder(pack_dir: Path, llama_dir: Path, device: str, quant: str):
    """Kimodo's own LLM2VecEncoder, loaded from local files (optionally bitsandbytes quantized)."""
    _require_encoder_files(pack_dir, llama_dir)
    src_dir = pack_dir / "src" / "kimodo"
    if str(src_dir) not in sys.path:
        sys.path.insert(0, str(src_dir))

    from kimodo.model.llm2vec import llm2vec_wrapper

    mntp = _local_mntp_dir(pack_dir, llama_dir)
    extra: dict[str, Any] = {}
    if quant != "none":
        import torch
        from transformers import BitsAndBytesConfig

        extra["quantization_config"] = (
            BitsAndBytesConfig(load_in_8bit=True)
            if quant == "int8"
            else BitsAndBytesConfig(load_in_4bit=True, bnb_4bit_quant_type="nf4", bnb_4bit_compute_dtype=torch.bfloat16)
        )
        extra["device_map"] = device
    original = llm2vec_wrapper.LLM2Vec.from_pretrained

    def from_pretrained(**kwargs):
        return original(**kwargs, **extra)

    llm2vec_wrapper.LLM2Vec.from_pretrained = from_pretrained
    os.environ["TEXT_ENCODER_DEVICE"] = device
    try:
        encoder = llm2vec_wrapper.LLM2VecEncoder(
            base_model_name_or_path=str(mntp),
            peft_model_name_or_path=str(pack_dir / "llm2vec_mntp_supervised"),
            dtype="bfloat16",
            llm_dim=4096,
            device=device,
        )
    finally:
        llm2vec_wrapper.LLM2Vec.from_pretrained = original
    # LLM2Vec wraps the prompt in Llama-3 chat tokens only for this exact name; a local path would skip it.
    name = encoder.model.model.config._name_or_path
    if name != LLAMA3_REPO:
        raise RuntimeError(f"text encoder reports '{name}', expected '{LLAMA3_REPO}'; embeddings would differ")
    return encoder


class CachedTextEncoder:
    """Kimodo text-encoder interface backed by the embedding cache; the real encoder loads only on a miss."""

    def __init__(self, cache, factory, device: str = "cpu"):
        self.cache = cache
        self.factory = factory
        self.device = device
        self.encoder = None
        self.hits = 0
        self.misses = 0
        self.load_s = 0.0
        self.encode_s = 0.0
        self._seen: dict[str, Any] = {}  # Kimodo asks again during diffusion; never reload for that

    def to(self, device=None, dtype=None):
        return self  # never let Kimodo.to("cuda") move an 8 B LLM onto the GPU

    def eval(self):
        return self

    def vector(self, prompt: str):
        if prompt in self._seen:
            return self._seen[prompt]
        vec = self.cache.load(prompt) if self.cache else None
        if vec is not None:
            self.hits += 1
            self._seen[prompt] = vec
            return vec
        self.misses += 1
        if self.encoder is None:
            t0 = time.perf_counter()
            self.encoder = self.factory()
            self.load_s = time.perf_counter() - t0
        t0 = time.perf_counter()
        feat, _ = self.encoder([prompt])
        vec = feat.detach().float().cpu().numpy().reshape(1, -1)
        self.encode_s += time.perf_counter() - t0
        if self.cache:
            self.cache.store(prompt, vec)
        self._seen[prompt] = vec
        return vec

    def __call__(self, text: list[str] | str):
        import numpy as np
        import torch

        single = isinstance(text, str)
        vecs = np.stack([self.vector(t) for t in ([text] if single else list(text))])
        out = torch.from_numpy(vecs).to(self.device)
        if single:
            return out[0], 1
        return out, [1] * len(vecs)


def _load_kimodo_offline(pack_dir: Path, device: str, denoiser_dtype: str, text_encoder):
    """Instantiate Kimodo-SOMA-RP-v1.2 strictly from local cache without network calls."""
    import torch
    from hydra.utils import instantiate
    from omegaconf import OmegaConf
    from torch import nn

    src_dir = pack_dir / "src" / "kimodo"
    ckpt_dir = pack_dir / "kimodo_soma_rp_v1.2"
    if not (src_dir / "kimodo").is_dir():
        raise FileNotFoundError(f"Missing nv-tlabs/kimodo source at {src_dir}. Run `yunreal setup --packs motion`.")
    if not (ckpt_dir / "config.yaml").is_file() or not (ckpt_dir / "model.safetensors").is_file():
        raise FileNotFoundError(f"Missing Kimodo checkpoint at {ckpt_dir}. Run `yunreal setup --packs motion`.")

    if str(src_dir) not in sys.path:
        sys.path.insert(0, str(src_dir))

    model_conf = OmegaConf.load(ckpt_dir / "config.yaml")
    runtime_conf = OmegaConf.create({"checkpoint_dir": str(ckpt_dir)})
    model_cfg = OmegaConf.to_container(OmegaConf.merge(model_conf, runtime_conf), resolve=True)
    model_cfg.pop("checkpoint_dir", None)
    model_cfg["text_encoder"] = None
    model_cfg["device"] = device

    model = instantiate(OmegaConf.create(model_cfg))
    if denoiser_dtype == "bf16" and str(device).startswith("cuda"):
        inner = model.denoiser
        # Keep motion_rep stats/buffers in fp32; cast only transformer denoiser submodules to bf16.
        base_d = getattr(inner, "model", inner)
        if hasattr(base_d, "root_model"):
            base_d.root_model.to(dtype=torch.bfloat16)
        if hasattr(base_d, "body_model"):
            base_d.body_model.to(dtype=torch.bfloat16)

        class _AutocastDenoiser(nn.Module):
            def __init__(self, wrapped: nn.Module):
                super().__init__()
                self.inner = wrapped

            def forward(self, *args, **kwargs):
                with torch.autocast("cuda", dtype=torch.bfloat16):
                    res = self.inner(*args, **kwargs)
                return res.float() if isinstance(res, torch.Tensor) else res

            def __getattr__(self, name: str):
                try:
                    return super().__getattr__(name)
                except AttributeError:
                    return getattr(self.inner, name)

        model.denoiser = _AutocastDenoiser(inner)

    model.text_encoder = text_encoder
    model.eval()
    return model


def generate_motion(args: argparse.Namespace) -> dict[str, Any]:
    _go_offline()
    pack_dir = Path(args.pack_dir) if args.pack_dir else default_pack_dir()
    text_dev = args.text_encoder_device or os.environ.get("TEXT_ENCODER_DEVICE") or "cpu"
    os.environ["TEXT_ENCODER_DEVICE"] = text_dev

    llama_dir = Path(args.llama_dir) if args.llama_dir else pack_dir / "text_encoders" / "llama"
    cache = None
    if not args.no_embed_cache:
        cache_root = Path(args.embed_cache) if args.embed_cache else embed_cache.default_cache_dir()
        cache = embed_cache.EmbeddingCache(cache_root, encoder_settings(args.quant))
    text_encoder = CachedTextEncoder(
        cache, lambda: _build_llm2vec_encoder(pack_dir, llama_dir, text_dev, args.quant), text_dev
    )

    t_start = time.perf_counter()
    rss_start = _rss_mb()
    # Encode first (from the cache or with Llama), then free the encoder before the diffusion model loads.
    text_encoder.vector(args.prompt)
    text_encoder.vector("")  # unconditional branch of classifier-free guidance
    text_encoder.encoder = None
    gc.collect()
    peak_rss = max(rss_start, _rss_mb())
    if args.encode_only:
        report = _text_report(args, text_encoder, text_dev)
        report["timing_s"]["total"] = round(time.perf_counter() - t_start, 3)
        report["memory_mb"] = _peak_memory_mb()
        _write_report(args.report, report)
        return report

    import numpy as np
    import torch

    device = args.device or ("cuda" if torch.cuda.is_available() else "cpu")
    if device.startswith("cuda") and not torch.cuda.is_available():
        raise RuntimeError("CUDA requested but torch.cuda.is_available() is False.")
    if device.startswith("cuda"):
        torch.cuda.empty_cache()
        torch.cuda.reset_peak_memory_stats()

    t_model_load0 = time.perf_counter()
    model = _load_kimodo_offline(pack_dir, device=device, denoiser_dtype=args.dtype, text_encoder=text_encoder)
    t_model_load = time.perf_counter() - t_model_load0
    peak_rss = max(peak_rss, _rss_mb())

    from kimodo.skeleton.transforms import to_standard_tpose

    fps = float(model.fps)
    num_frames = max(15, min(300, int(round(args.duration * fps))))

    torch.manual_seed(args.seed)
    if device.startswith("cuda"):
        torch.cuda.manual_seed_all(args.seed)
    text_encoder.device = device  # embeddings go straight to the denoiser

    if device.startswith("cuda"):
        torch.cuda.synchronize()
    t_gen0 = time.perf_counter()
    out = model(
        prompts=args.prompt,
        num_frames=num_frames,
        num_denoising_steps=args.steps,
        post_processing=False,
        return_numpy=False,
        progress_bar=lambda x: x,
    )
    if device.startswith("cuda"):
        torch.cuda.synchronize()
    t_gen = time.perf_counter() - t_gen0
    peak_rss = max(peak_rss, _rss_mb())

    skel77 = model.output_skeleton
    std_local, std_global = to_standard_tpose(out["local_rot_mats"].float().cpu(), skel77)

    # Neutral T-pose joint positions (computed via FK with identity local rotations in standard T-pose)
    id_std = torch.eye(3, dtype=torch.float32).view(1, 1, 3, 3).repeat(1, skel77.nbjoints, 1, 1)
    from kimodo.skeleton.transforms import from_standard_tpose

    tpose_local_raw, _ = from_standard_tpose(id_std, skel77)
    _, tpose_joints, _ = skel77.fk(tpose_local_raw, skel77.neutral_joints[skel77.root_idx : skel77.root_idx + 1].float().cpu())

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    np.savez(
        out_path,
        posed_joints=out["posed_joints"].detach().cpu().float().numpy(),
        local_rot_mats=out["local_rot_mats"].detach().cpu().float().numpy(),
        global_rot_mats=out["global_rot_mats"].detach().cpu().float().numpy(),
        std_local_rot_mats=std_local.detach().cpu().float().numpy(),
        std_global_rot_mats=std_global.detach().cpu().float().numpy(),
        root_positions=out["root_positions"].detach().cpu().float().numpy(),
        foot_contacts=out["foot_contacts"].detach().cpu().float().numpy(),
        neutral_joints=skel77.neutral_joints.detach().cpu().float().numpy(),
        tpose_joints=tpose_joints[0].detach().cpu().float().numpy(),
        joint_names=np.array(skel77.bone_order_names),
        parent_indices=skel77.joint_parents.detach().cpu().numpy().astype(np.int32),
        fps=np.array([fps], dtype=np.float32),
        prompt=np.array([args.prompt]),
    )

    peak_vram_alloc_mb = 0.0
    peak_vram_reserved_mb = 0.0
    if device.startswith("cuda"):
        peak_vram_alloc_mb = torch.cuda.max_memory_allocated() / (1024.0 * 1024.0)
        peak_vram_reserved_mb = torch.cuda.max_memory_reserved() / (1024.0 * 1024.0)

    report = _text_report(args, text_encoder, text_dev)
    report["timing_s"].update(
        model_load=round(t_model_load, 3),
        diffusion_denoise=round(t_gen, 3),
        total=round(time.perf_counter() - t_start, 3),
    )
    report.update(
        denoiser_device=device,
        denoiser_dtype=args.dtype,
        skeleton=skel77.name,
        joint_count=int(skel77.nbjoints),
        fps=fps,
        num_frames=num_frames,
        duration_s=round(num_frames / fps, 3),
        diffusion_steps=args.steps,
        seed=args.seed,
        out_npz=str(out_path),
    )
    report["memory_mb"] = {
        "rss_start": round(rss_start, 1),
        **_peak_memory_mb(),
        "peak_vram_allocated": round(peak_vram_alloc_mb, 1),
        "peak_vram_reserved": round(peak_vram_reserved_mb, 1),
    }
    _write_report(args.report, report)
    gc.collect()
    return report


def _text_report(args: argparse.Namespace, enc: CachedTextEncoder, text_dev: str) -> dict[str, Any]:
    return {
        "prompt": args.prompt,
        "text_encoder": "llm2vec-llama3-8b",
        "text_encoder_device": text_dev,
        "quant": args.quant,
        "embed_cache": {"enabled": enc.cache is not None, "hits": enc.hits, "misses": enc.misses},
        "text_encoder_loaded": enc.load_s > 0.0,
        "offline": True,
        "timing_s": {"text_encoder_load": round(enc.load_s, 3), "text_encode": round(enc.encode_s, 4)},
    }


def _write_report(path: str, report: dict[str, Any]) -> None:
    if path:
        rpath = Path(path)
        rpath.parent.mkdir(parents=True, exist_ok=True)
        rpath.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")


def parse_args(argv=None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--prompt", required=True, help="English motion prompt (e.g. 'A person walks forward naturally.')")
    ap.add_argument("--out", default="", help="Output somaskel77 .npz path (required unless --encode-only)")
    ap.add_argument("--duration", type=float, default=3.5, help="Duration in seconds (0.5..10.0, 30 fps)")
    ap.add_argument("--steps", type=int, default=50, help="DDIM diffusion steps (default 50; upstream CLI default 100)")
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--dtype", choices=["fp32", "bf16"], default="fp32", help="Kimodo denoiser precision")
    ap.add_argument("--device", default="", help="Denoiser device (default: cuda if available else cpu)")
    ap.add_argument(
        "--quant",
        choices=["none", "int8", "nf4"],
        default="none",
        help="Llama weight quantization (bitsandbytes, `setup --with-optional`); default none = official bf16",
    )
    ap.add_argument("--embed-cache", default="", help="Prompt-embedding cache folder (default: %%LOCALAPPDATA%%/YunReal/motion_embed_cache)")
    ap.add_argument("--no-embed-cache", action="store_true", help="Always run the text encoder and store nothing")
    ap.add_argument("--encode-only", action="store_true", help="Only fill the embedding cache (no diffusion, no --out)")
    ap.add_argument(
        "--text-encoder-device",
        default="",
        help="Overrides TEXT_ENCODER_DEVICE (default: cpu)",
    )
    ap.add_argument("--pack-dir", default="", help="Override pack cache folder (default: %%LOCALAPPDATA%%/YunReal/models/kimodo-soma-rp-v1.2)")
    ap.add_argument("--llama-dir", default="", help="Meta-Llama-3-8B-Instruct folder (default: <pack>/text_encoders/llama)")
    ap.add_argument("--report", default="", help="Optional JSON metrics report output path")
    return ap.parse_args(argv)


def main(argv=None) -> int:
    args = parse_args(argv)
    if not args.out and not args.encode_only:
        print("motion_gen error: --out is required", file=sys.stderr)
        return 2
    try:
        rep = generate_motion(args)
    except Exception as exc:
        print(f"motion_gen error: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(rep, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
