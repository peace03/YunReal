"""FlashAttention's MHA module (self: Wqkv; cross: Wq + Wkv; out_proj), on SDPA."""
import torch.nn as nn

from .. import _attend


class MHA(nn.Module):
    def __init__(self, embed_dim, num_heads, cross_attn=False, bias=True, **_):
        super().__init__()
        self.cross_attn = cross_attn
        self.num_heads = num_heads
        if cross_attn:
            self.Wq = nn.Linear(embed_dim, embed_dim, bias=bias)
            self.Wkv = nn.Linear(embed_dim, embed_dim * 2, bias=bias)
        else:
            self.Wqkv = nn.Linear(embed_dim, embed_dim * 3, bias=bias)
        self.out_proj = nn.Linear(embed_dim, embed_dim, bias=bias)

    def forward(self, x, x_kv=None, **_):
        b, n = x.shape[:2]
        if self.cross_attn:
            q = self.Wq(x).reshape(b, n, self.num_heads, -1)
            k, v = self.Wkv(x_kv).reshape(b, x_kv.shape[1], 2, self.num_heads, -1).unbind(dim=2)
        else:
            q, k, v = self.Wqkv(x).reshape(b, n, 3, self.num_heads, -1).unbind(dim=2)
        return self.out_proj(_attend(q, k, v).reshape(b, n, -1))
