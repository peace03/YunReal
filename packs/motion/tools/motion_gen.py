#!/usr/bin/env python3
"""Offline text-to-full-body-motion generator for YunReal pack:motion (Phase H-c).

Runs frozen NVIDIA Kimodo-SOMA-RP-v1.2 (somaskel77 output) strictly offline from the local
YunReal model cache (%YR_MODEL_CACHE% or %LOCALAPPDATA%/YunReal/models/kimodo-soma-rp-v1.2).

Guardrails:
  - Always sets HF_HUB_DISABLE_IMPLICIT_TOKEN=1 and HF_HUB_OFFLINE=1.
  - Never reads/prints/uses any Hugging Face token, never bypasses gated repos.
  - Default text encoder is the ungated Apache-2.0 Qwen3-0.6B adapter (Qwen/Qwen3-Embedding-0.6B +
    ubaada/kimodo-qwen3-0.6b-adapter), running on TEXT_ENCODER_DEVICE (default: cpu) so 8 GB GPUs
    keep VRAM headroom for Kimodo diffusion.
  - Official upstream Meta-Llama-3-8B-Instruct LLM2Vec text encoder is supported ONLY when the user
    has accepted Meta's terms themselves and points --llama-dir / TEXT_ENCODERS_DIR at local files.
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

# Hard guardrail: strictly anonymous & offline before importing transformers / huggingface_hub.
os.environ["HF_HUB_DISABLE_IMPLICIT_TOKEN"] = "1"
os.environ["HF_HUB_OFFLINE"] = "1"
os.environ["TRANSFORMERS_OFFLINE"] = "1"

LLAMA3_CONSENT_URL = "https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct"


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


def _build_qwen3_encoder(pack_dir: Path, device: str, dtype_name: str):
    """Load local Qwen3-Embedding-0.6B + ubaada/kimodo-qwen3-0.6b-adapter offline."""
    import numpy as np
    import torch
    import torch.nn.functional as F
    from peft import LoraConfig, get_peft_model, set_peft_model_state_dict
    from safetensors.torch import load_file
    from torch import nn
    from transformers import AutoModel, AutoTokenizer

    base_dir = pack_dir / "qwen3_embedding_0.6b"
    adapter_dir = pack_dir / "qwen3_adapter"
    cfg_path = adapter_dir / "config.json"
    weights_path = adapter_dir / "adapter.safetensors"
    if not base_dir.is_dir() or not cfg_path.is_file() or not weights_path.is_file():
        raise FileNotFoundError(
            f"Missing Qwen3 adapter cache under {pack_dir}. Run `yunreal setup --packs motion` first."
        )

    cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
    proj_cfg = cfg["projector"]
    lora_cfg = LoraConfig(**cfg["lora"])

    class KimodoProjector(nn.Module):
        def __init__(self, in_dim: int, hidden_dim: int, out_dim: int, dropout: float = 0.05):
            super().__init__()
            self.net = nn.Sequential(
                nn.Linear(in_dim, hidden_dim),
                nn.LayerNorm(hidden_dim),
                nn.GELU(),
                nn.Dropout(dropout),
                nn.Linear(hidden_dim, hidden_dim),
                nn.LayerNorm(hidden_dim),
                nn.GELU(),
                nn.Dropout(dropout),
                nn.Linear(hidden_dim, out_dim),
            )

        def forward(self, x: torch.Tensor) -> torch.Tensor:
            return self.net(x)

    class OfflineQwen3KimodoEncoder:
        """Non-nn.Module wrapper so Kimodo.to('cuda') never moves CPU text encoder onto VRAM."""

        def __init__(self, backbone, tokenizer, projector, dev: str, max_length: int, llm_dim: int):
            self.backbone = backbone.to(dev).eval()
            self.tokenizer = tokenizer
            self.projector = projector.to(dev).eval()
            self.device = dev
            self.max_length = max_length
            self.llm_dim = llm_dim

        def to(self, device=None, dtype=None):
            return self

        def eval(self):
            self.backbone.eval()
            self.projector.eval()
            return self

        @torch.no_grad()
        def __call__(self, text: list[str] | str):
            is_str = isinstance(text, str)
            texts = [text] if is_str else list(text)
            out = torch.zeros((len(texts), self.llm_dim), dtype=torch.float32, device=self.device)
            idx = [i for i, t in enumerate(texts) if t.strip()]
            if idx:
                non_empty = [texts[i] for i in idx]
                enc = self.tokenizer(
                    non_empty,
                    padding=True,
                    truncation=True,
                    max_length=self.max_length,
                    return_tensors="pt",
                ).to(self.device)
                hidden = self.backbone(**enc).last_hidden_state
                mask = enc["attention_mask"]
                if (mask[:, -1].sum() == mask.shape[0]).item():
                    pooled = hidden[:, -1]
                else:
                    seq_lens = mask.sum(dim=1) - 1
                    pooled = hidden[torch.arange(hidden.shape[0], device=hidden.device), seq_lens]
                pooled = F.normalize(pooled.float(), p=2, dim=-1)
                out[idx] = self.projector(pooled)
            encoded = out[:, None, :]
            lengths = np.ones(len(encoded), dtype=int).tolist()
            if is_str:
                return encoded[0], lengths[0]
            return encoded, lengths

    sd = load_file(str(weights_path))
    lora_sd = {k[len("lora.") :]: v for k, v in sd.items() if k.startswith("lora.")}
    proj_sd = {k[len("projector.") :]: v.float() for k, v in sd.items() if k.startswith("projector.")}

    torch_dtype = getattr(torch, dtype_name)
    tokenizer = AutoTokenizer.from_pretrained(str(base_dir), padding_side="left", local_files_only=True)
    backbone = AutoModel.from_pretrained(str(base_dir), dtype=torch_dtype, local_files_only=True)
    backbone = get_peft_model(backbone, lora_cfg)
    set_peft_model_state_dict(backbone, lora_sd)
    backbone = backbone.merge_and_unload()
    for p in backbone.parameters():
        p.requires_grad = False

    projector = KimodoProjector(**proj_cfg)
    projector.load_state_dict(proj_sd)
    for p in projector.parameters():
        p.requires_grad = False

    return OfflineQwen3KimodoEncoder(
        backbone=backbone,
        tokenizer=tokenizer,
        projector=projector,
        dev=device,
        max_length=int(cfg.get("max_length", 256)),
        llm_dim=int(cfg.get("llm_dim", 4096)),
    )


def _build_llm2vec_encoder(llama_dir: Path | None, mntp_dir: Path | None, sup_dir: Path | None, device: str):
    """Offline loader for user-supplied Meta-Llama-3-8B-Instruct + McGill-NLP LLM2Vec adapters."""
    if not llama_dir or not llama_dir.is_dir() or not (llama_dir / "config.json").is_file():
        raise RuntimeError(
            "Official Kimodo default text encoder requires Meta-Llama-3-8B-Instruct, which is behind a "
            f"manual Hugging Face terms gate:\n  {LLAMA3_CONSENT_URL}\n"
            "yunreal never downloads gated weights or mirrors automatically. Accept the terms with your own "
            "account, download locally, and pass --llama-dir / --mntp-dir / --mntp-sup-dir, or use the "
            "non-gated Apache-2.0 adapter (`--text-encoder qwen3`)."
        )
    if not mntp_dir or not mntp_dir.is_dir() or not sup_dir or not sup_dir.is_dir():
        raise RuntimeError(
            "LLM2Vec local mode requires --mntp-dir (McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp) "
            "and --mntp-sup-dir (McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp-supervised)."
        )
    from kimodo.model.llm2vec.llm2vec_wrapper import LLM2VecEncoder

    os.environ["TEXT_ENCODER_DEVICE"] = device
    return LLM2VecEncoder(
        base_model_name_or_path=str(mntp_dir),
        peft_model_name_or_path=str(sup_dir),
        dtype="bfloat16",
        llm_dim=4096,
        device=device,
    )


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
    pack_dir = Path(args.pack_dir) if args.pack_dir else default_pack_dir()
    text_dev = args.text_encoder_device or os.environ.get("TEXT_ENCODER_DEVICE") or "cpu"
    os.environ["TEXT_ENCODER_DEVICE"] = text_dev

    if args.text_encoder == "llm2vec":
        _build_llm2vec_encoder(
            Path(args.llama_dir) if args.llama_dir else None,
            Path(args.mntp_dir) if args.mntp_dir else None,
            Path(args.mntp_sup_dir) if args.mntp_sup_dir else None,
            text_dev,
        )

    import numpy as np
    import torch

    device = args.device or ("cuda" if torch.cuda.is_available() else "cpu")
    if device.startswith("cuda") and not torch.cuda.is_available():
        raise RuntimeError("CUDA requested but torch.cuda.is_available() is False.")

    t_start = time.perf_counter()
    rss_start = _rss_mb()
    peak_rss = rss_start

    if device.startswith("cuda"):
        torch.cuda.empty_cache()
        torch.cuda.reset_peak_memory_stats()

    t_enc_load0 = time.perf_counter()
    if args.text_encoder == "qwen3":
        enc_dtype = "bfloat16" if text_dev != "cpu" else "float32"
        text_encoder = _build_qwen3_encoder(pack_dir, device=text_dev, dtype_name=enc_dtype)
    else:
        src_dir = pack_dir / "src" / "kimodo"
        if str(src_dir) not in sys.path:
            sys.path.insert(0, str(src_dir))
        text_encoder = _build_llm2vec_encoder(
            Path(args.llama_dir), Path(args.mntp_dir), Path(args.mntp_sup_dir), text_dev
        )
    t_enc_load = time.perf_counter() - t_enc_load0
    peak_rss = max(peak_rss, _rss_mb())

    t_model_load0 = time.perf_counter()
    model = _load_kimodo_offline(pack_dir, device=device, denoiser_dtype=args.dtype, text_encoder=text_encoder)
    t_model_load = time.perf_counter() - t_model_load0
    peak_rss = max(peak_rss, _rss_mb())

    from kimodo.skeleton.transforms import to_standard_tpose

    fps = float(model.fps)
    num_frames = max(15, min(300, int(round(args.duration * fps))))

    # Measure text encoding separately so we report honest CPU text-encode vs GPU denoising times.
    torch.manual_seed(args.seed)
    if device.startswith("cuda"):
        torch.cuda.manual_seed_all(args.seed)
        torch.cuda.synchronize()
    t_text0 = time.perf_counter()
    text_feat, text_len = text_encoder([args.prompt])
    t_text = time.perf_counter() - t_text0
    peak_rss = max(peak_rss, _rss_mb())

    # Inject precomputed embedding for the timed diffusion run (exact same call semantics).
    class _CachedEncoder:
        def __call__(self, texts):
            if len(texts) == 1 and texts[0].strip() == args.prompt.strip():
                return text_feat, text_len
            return text_encoder(texts)

    model.text_encoder = _CachedEncoder()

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

    report = {
        "prompt": args.prompt,
        "text_encoder": args.text_encoder,
        "text_encoder_device": text_dev,
        "denoiser_device": device,
        "denoiser_dtype": args.dtype,
        "skeleton": skel77.name,
        "joint_count": int(skel77.nbjoints),
        "fps": fps,
        "num_frames": num_frames,
        "duration_s": round(num_frames / fps, 3),
        "diffusion_steps": args.steps,
        "seed": args.seed,
        "offline": True,
        "hf_hub_disable_implicit_token": os.environ.get("HF_HUB_DISABLE_IMPLICIT_TOKEN"),
        "timing_s": {
            "text_encoder_load": round(t_enc_load, 3),
            "model_load": round(t_model_load, 3),
            "text_encode": round(t_text, 4),
            "diffusion_denoise": round(t_gen, 3),
            "total": round(time.perf_counter() - t_start, 3),
        },
        "memory_mb": {
            "rss_start": round(rss_start, 1),
            "peak_rss": round(peak_rss, 1),
            "peak_vram_allocated": round(peak_vram_alloc_mb, 1),
            "peak_vram_reserved": round(peak_vram_reserved_mb, 1),
        },
        "out_npz": str(out_path),
    }
    if args.report:
        rpath = Path(args.report)
        rpath.parent.mkdir(parents=True, exist_ok=True)
        rpath.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    gc.collect()
    return report


def parse_args(argv=None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--prompt", required=True, help="English motion prompt (e.g. 'A person walks forward naturally.')")
    ap.add_argument("--out", required=True, help="Output somaskel77 .npz path")
    ap.add_argument("--duration", type=float, default=3.5, help="Duration in seconds (0.5..10.0, 30 fps)")
    ap.add_argument("--steps", type=int, default=50, help="DDIM diffusion steps (default 50; upstream CLI default 100)")
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--dtype", choices=["fp32", "bf16"], default="fp32", help="Kimodo denoiser precision")
    ap.add_argument("--device", default="", help="Denoiser device (default: cuda if available else cpu)")
    ap.add_argument(
        "--text-encoder",
        choices=["qwen3", "llm2vec"],
        default="qwen3",
        help="qwen3 = ungated Apache-2.0 adapter (default); llm2vec = user-supplied local Llama-3-8B",
    )
    ap.add_argument(
        "--text-encoder-device",
        default="",
        help="Overrides TEXT_ENCODER_DEVICE (default: cpu)",
    )
    ap.add_argument("--pack-dir", default="", help="Override pack cache folder (default: %LOCALAPPDATA%/YunReal/models/kimodo-soma-rp-v1.2)")
    ap.add_argument("--llama-dir", default="", help="Local Meta-Llama-3-8B-Instruct directory (only with --text-encoder llm2vec)")
    ap.add_argument("--mntp-dir", default="", help="Local LLM2Vec MNTP adapter directory")
    ap.add_argument("--mntp-sup-dir", default="", help="Local LLM2Vec MNTP-supervised adapter directory")
    ap.add_argument("--report", default="", help="Optional JSON metrics report output path")
    return ap.parse_args(argv)


def main(argv=None) -> int:
    args = parse_args(argv)
    try:
        rep = generate_motion(args)
    except Exception as exc:
        print(f"motion_gen error: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(rep, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
