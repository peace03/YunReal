"""Point-cloud perceiver encoder for UniRig's checkpoints.

Upstream ships this part as GPL-3.0 code, which this pack neither downloads nor uses. This is an own
implementation written from the released checkpoints' tensor names and shapes and the model config,
in the transformer layout of OpenAI's Shap-E / Point-E (MIT): Fourier point features, FPS-sampled
query points, one cross-attention block, N self-attention blocks, a final LayerNorm.
"""
import torch
import torch.nn as nn
import torch.nn.functional as F


class Mlp(nn.Module):
    def __init__(self, width):
        super().__init__()
        self.c_fc = nn.Linear(width, width * 4)
        self.c_proj = nn.Linear(width * 4, width)

    def forward(self, x):
        return self.c_proj(F.gelu(self.c_fc(x)))


def _attention(q, k, v, heads):
    b, n, w = q.shape
    q, k, v = (t.reshape(b, -1, heads, w // heads).transpose(1, 2) for t in (q, k, v))
    return F.scaled_dot_product_attention(q, k, v).transpose(1, 2).reshape(b, n, w)


class SelfAttention(nn.Module):
    def __init__(self, width, heads, qkv_bias):
        super().__init__()
        self.heads = heads
        self.c_qkv = nn.Linear(width, width * 3, bias=qkv_bias)
        self.c_proj = nn.Linear(width, width)

    def forward(self, x):
        b, n, w = x.shape
        qkv = self.c_qkv(x).reshape(b, n, self.heads, -1)
        q, k, v = (t.reshape(b, n, w) for t in qkv.chunk(3, dim=-1))
        return self.c_proj(_attention(q, k, v, self.heads))


class CrossAttention(nn.Module):
    def __init__(self, width, heads, qkv_bias):
        super().__init__()
        self.heads = heads
        self.c_q = nn.Linear(width, width, bias=qkv_bias)
        self.c_kv = nn.Linear(width, width * 2, bias=qkv_bias)
        self.c_proj = nn.Linear(width, width)

    def forward(self, x, data):
        b, n, w = data.shape
        kv = self.c_kv(data).reshape(b, n, self.heads, -1)
        k, v = (t.reshape(b, n, w) for t in kv.chunk(2, dim=-1))
        return self.c_proj(_attention(self.c_q(x), k, v, self.heads))


class CrossBlock(nn.Module):
    def __init__(self, width, heads, qkv_bias):
        super().__init__()
        self.attn = CrossAttention(width, heads, qkv_bias)
        self.ln_1, self.ln_2, self.ln_3 = nn.LayerNorm(width), nn.LayerNorm(width), nn.LayerNorm(width)
        self.mlp = Mlp(width)

    def forward(self, x, data):
        x = x + self.attn(self.ln_1(x), self.ln_2(data))
        return x + self.mlp(self.ln_3(x))


class SelfBlock(nn.Module):
    def __init__(self, width, heads, qkv_bias):
        super().__init__()
        self.attn = SelfAttention(width, heads, qkv_bias)
        self.ln_1, self.ln_2 = nn.LayerNorm(width), nn.LayerNorm(width)
        self.mlp = Mlp(width)

    def forward(self, x):
        x = x + self.attn(self.ln_1(x))
        return x + self.mlp(self.ln_2(x))


class Stack(nn.Module):
    def __init__(self, width, heads, layers, qkv_bias):
        super().__init__()
        self.resblocks = nn.ModuleList(SelfBlock(width, heads, qkv_bias) for _ in range(layers))

    def forward(self, x):
        for block in self.resblocks:
            x = block(x)
        return x


class Encoder(nn.Module):
    def __init__(self, width, heads, layers, num_freqs, point_feats, qkv_bias, use_ln_post):
        super().__init__()
        self.register_buffer("freqs", 2.0 ** torch.arange(num_freqs, dtype=torch.float32), persistent=False)
        self.input_proj = nn.Linear(3 * (2 * num_freqs + 1) + point_feats, width)
        self.cross_attn = CrossBlock(width, heads, qkv_bias)
        self.self_attn = Stack(width, heads, layers, qkv_bias)
        self.ln_post = nn.LayerNorm(width) if use_ln_post else nn.Identity()

    def embed(self, pc, feats):
        e = (pc[..., None] * self.freqs.to(pc.dtype)).flatten(-2)
        return self.input_proj(torch.cat([pc, e.sin(), e.cos(), feats], dim=-1).to(self.input_proj.weight.dtype))


@torch.no_grad()
def farthest_points(pc, count):
    """(B, N, 3) -> (B, count) indices, starting at point 0."""
    b, n, _ = pc.shape
    pc = pc.float()
    idx = torch.zeros(b, count, dtype=torch.long, device=pc.device)
    dist = torch.full((b, n), float("inf"), device=pc.device)
    last = torch.zeros(b, dtype=torch.long, device=pc.device)
    rows = torch.arange(b, device=pc.device)
    for i in range(count):
        idx[:, i] = last
        dist = torch.minimum(dist, ((pc - pc[rows, last][:, None]) ** 2).sum(-1))
        last = dist.argmax(dim=1)
    return idx


class PointPerceiverEncoder(nn.Module):
    """Same call surface UniRig uses: `.width` and `.encode_latents(pc, feats)`."""

    def __init__(self, num_freqs=8, point_feats=3, width=512, heads=8, num_encoder_layers=16, qkv_bias=False,
                 use_ln_post=True, token_num=1024, **_):
        super().__init__()
        self.width, self.token_num = width, token_num
        self.encoder = Encoder(width, heads, num_encoder_layers, num_freqs, point_feats, qkv_bias, use_ln_post)

    def encode_latents(self, pc, feats):
        idx = farthest_points(pc, min(self.token_num, pc.shape[1]))[..., None]
        query = self.encoder.embed(pc.gather(1, idx.expand(-1, -1, 3)), feats.gather(1, idx.expand(-1, -1, feats.shape[-1])))
        x = self.encoder.cross_attn(query, self.encoder.embed(pc, feats))
        latents = self.encoder.ln_post(self.encoder.self_attn(x))
        return None, latents, latents.shape[1], None
