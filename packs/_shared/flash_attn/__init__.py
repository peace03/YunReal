"""Minimal stand-in for the `flash_attn` entry points UniRig and TRELLIS call (no CUDA build needed).

Same maths on torch.nn.functional.scaled_dot_product_attention: inputs are (tokens, heads, dim),
sequences are cut by cumulative lengths, softmax scale defaults to 1 / sqrt(dim).
`modules.mha.MHA` keeps FlashAttention's parameter names so upstream checkpoints load unchanged.
"""
import torch
import torch.nn.functional as F

__version__ = "0.0.0+yunreal.sdpa"


def _attend(q, k, v, scale=None, dropout_p=0.0):
    """(B, L, H, D) -> (B, L, H, D)."""
    out = F.scaled_dot_product_attention(q.transpose(1, 2), k.transpose(1, 2), v.transpose(1, 2),
                                         dropout_p=dropout_p, scale=scale)
    return out.transpose(1, 2)


def _split(cu):
    cu = cu.tolist()
    return [(a, b) for a, b in zip(cu[:-1], cu[1:])]


def flash_attn_qkvpacked_func(qkv, dropout_p=0.0, softmax_scale=None, **_):
    q, k, v = qkv.unbind(dim=2)  # (B, L, 3, H, D)
    return _attend(q, k, v, softmax_scale, dropout_p)


def flash_attn_varlen_func(q, k, v, cu_seqlens_q, cu_seqlens_k, max_seqlen_q=None, max_seqlen_k=None,
                           dropout_p=0.0, softmax_scale=None, **_):
    sq, sk = _split(cu_seqlens_q), _split(cu_seqlens_k)
    lq, lk = {b - a for a, b in sq}, {b - a for a, b in sk}
    if len(lq) == 1 and len(lk) == 1:  # equal windows (the common case): one batched call
        n, a, b = len(sq), lq.pop(), lk.pop()
        h, d = q.shape[1], q.shape[2]
        out = _attend(q.reshape(n, a, h, d), k.reshape(n, b, h, d), v.reshape(n, b, h, -1), softmax_scale, dropout_p)
        return out.reshape(n * a, h, -1)
    out = [_attend(q[None, a:b], k[None, c:e], v[None, c:e], softmax_scale, dropout_p)[0]
           for (a, b), (c, e) in zip(sq, sk) if b > a]
    return torch.cat(out, dim=0)


def flash_attn_varlen_qkvpacked_func(qkv, cu_seqlens, max_seqlen=None, dropout_p=0.0, softmax_scale=None, **_):
    q, k, v = qkv.unbind(dim=1)  # (T, 3, H, D)
    return flash_attn_varlen_func(q, k, v, cu_seqlens, cu_seqlens, dropout_p=dropout_p, softmax_scale=softmax_scale)


def flash_attn_varlen_kvpacked_func(q, kv, cu_seqlens_q, cu_seqlens_k, max_seqlen_q=None, max_seqlen_k=None,
                                    dropout_p=0.0, softmax_scale=None, **_):
    k, v = kv.unbind(dim=1)
    return flash_attn_varlen_func(q, k, v, cu_seqlens_q, cu_seqlens_k, dropout_p=dropout_p, softmax_scale=softmax_scale)
