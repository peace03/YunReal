/*
 * SPDX-FileCopyrightText: Copyright (c) 2020, 2021, 2022 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Copyright (c) Microsoft Corporation. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Vendor-neutral Vulkan 1.3 compute shader port of the DirectStorage GDeflate 1.0 decompressor.
 * Processes batched 64 KiB independent tiles (32 interleaved bitstreams per tile) in a single
 * dispatch(tileCount, 1, 1). Host sorts TileJob entries by compressed size descending (LPT)
 * so small and large assets share one dispatch with minimal tail latency and zero vendor-specific
 * wave/subgroup intrinsics.
 */

static const uint NUM_BITSTREAMS = 32u;
static const uint NUM_THREADS = 32u;

struct TileJob {
    uint inPos;
    uint inSize;
    uint outPos;
    uint outSize;
};

[[vk::binding(0, 0)]] ByteAddressBuffer g_input;
[[vk::binding(1, 0)]] ByteAddressBuffer g_jobs;
[[vk::binding(2, 0)]] RWByteAddressBuffer g_output;

groupshared uint g_tmp[NUM_THREADS];
groupshared uint g_tmp1[NUM_THREADS];
groupshared uint g_tmp2[NUM_THREADS];
groupshared uint g_tmp3[NUM_THREADS];
groupshared uint g_code_lens[64];       // 4-bit code length nibbles (up to 512 entries)
groupshared uint g_lut_symbols[320];    // 288 literal/length + 32 distance symbols
groupshared uint g_dec_base_codes[32];  // 0..15 litlen, 16..31 dist
groupshared uint g_dec_offsets[32];     // 0..15 litlen, 16..31 dist

uint mask_bits(uint n) {
    return (n >= 32u) ? 0xffffffffu : ((1u << n) - 1u);
}

uint lt_mask(uint tid) {
    return mask_bits(tid);
}

uint extract_bits(uint data, uint pos, uint n, uint base_val) {
    return ((data >> pos) & mask_bits(n)) + base_val;
}

uint group_vote(bool p, uint tid) {
    g_tmp1[tid] = p ? (1u << tid) : 0u;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint i = NUM_THREADS / 2u; i > 0u; i >>= 1u) {
        if (tid < i) {
            g_tmp1[tid] |= g_tmp1[tid + i];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    uint ballot = g_tmp1[0];
    GroupMemoryBarrierWithGroupSync();
    return ballot;
}

uint group_shuffle(uint value, uint idx, uint tid) {
    g_tmp1[tid] = value;
    GroupMemoryBarrierWithGroupSync();
    uint res = g_tmp1[idx];
    GroupMemoryBarrierWithGroupSync();
    return res;
}

uint group_broadcast(uint value, uint idx, uint tid) {
    GroupMemoryBarrierWithGroupSync();
    if (tid == idx) {
        g_tmp1[0] = value;
    }
    GroupMemoryBarrierWithGroupSync();
    return g_tmp1[0];
}

uint group_scan_exclusive(uint value, uint tid) {
    uint sum = value;
    [unroll]
    for (uint i = 1u; i < NUM_THREADS; i *= 2u) {
        uint other = group_shuffle(sum, (tid >= i) ? (tid - i) : 0u, tid);
        sum += (tid >= i) ? other : 0u;
    }
    return sum - value;
}

uint group_scan16_inclusive(uint value, uint tid) {
    [unroll]
    for (uint i = 1u; i < NUM_THREADS / 2u; i *= 2u) {
        uint other = group_shuffle(value, ((tid & 15u) >= i) ? (tid - i) : tid, tid);
        value += ((tid & 15u) >= i) ? other : 0u;
    }
    return value;
}

uint group_match(uint value, uint tid) {
    g_tmp1[tid] = value;
    GroupMemoryBarrierWithGroupSync();
    uint m = 0u;
    [unroll]
    for (uint i = 0u; i < NUM_THREADS; ++i) {
        m |= (g_tmp1[i] == value) ? (1u << i) : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    return m;
}

uint read_output_byte(uint offset) {
    uint offset_mod4 = offset & 3u;
    uint aligned = offset - offset_mod4;
    uint shift = offset_mod4 << 3u;
    return (g_output.Load(aligned) >> shift) & 0xffu;
}

void store_output_byte(uint offset, uint data) {
    uint offset_mod4 = offset & 3u;
    uint aligned = offset - offset_mod4;
    uint shift = offset_mod4 << 3u;
    g_output.InterlockedOr(aligned, (data & 0xffu) << shift);
}

struct BitReader {
    uint base_pos;
    uint cnt;
    uint buf_lo;
    uint buf_hi;

    [mutating]
    void init(uint in_pos, uint tid) {
        cnt = NUM_BITSTREAMS;
        buf_lo = g_input.Load(in_pos + tid * 4u);
        buf_hi = 0u;
        base_pos = in_pos + NUM_BITSTREAMS * 4u;
    }

    [mutating]
    void refill(bool p, uint tid) {
        bool need = p && (cnt < NUM_BITSTREAMS);
        uint ballot = group_vote(need, tid);
        uint offset = countbits(ballot & lt_mask(tid)) * 4u;
        if (need) {
            uint word = g_input.Load(base_pos + offset);
            if (cnt == 0u) {
                buf_lo = word;
                buf_hi = 0u;
            } else {
                buf_lo |= (word << cnt);
                buf_hi |= (word >> (32u - cnt));
            }
            cnt += NUM_BITSTREAMS;
        }
        base_pos += countbits(ballot) * 4u;
    }

    [mutating]
    void eat(uint n, uint tid, bool p) {
        if (p && n > 0u) {
            if (n >= 32u) {
                buf_lo = (n == 32u) ? buf_hi : (buf_hi >> (n - 32u));
                buf_hi = 0u;
            } else {
                buf_lo = (buf_lo >> n) | (buf_hi << (32u - n));
                buf_hi >>= n;
            }
            cnt -= n;
        }
        refill(p, tid);
    }

    uint peek_n(uint n) {
        return buf_lo & mask_bits(n);
    }

    uint peek_all() {
        return buf_lo;
    }

    [mutating]
    uint read_bits(uint n, uint tid, bool p) {
        uint bits = p ? (buf_lo & mask_bits(n)) : 0u;
        eat(n, tid, p);
        return bits;
    }
};

uint get_4b(uint i) {
    return (g_code_lens[i >> 3u] >> (4u * (i & 7u))) & 15u;
}

void set_4b(uint nibble, uint n, uint i) {
    uint nibbles = nibble;
    nibbles |= (nibbles << 4u);
    nibbles |= (nibbles << 8u);
    nibbles |= (nibbles << 16u);
    // Keep only the lowest n nibbles (n is in [1, 6]).
    uint keep_mask = mask_bits(n * 4u);
    nibbles &= keep_mask;

    uint word_idx = i >> 3u;
    uint shift = i & 7u;
    InterlockedOr(g_code_lens[word_idx], nibbles << (shift * 4u));
    if (shift + n > 8u) {
        InterlockedOr(g_code_lens[word_idx + 1u], nibbles >> ((8u - shift) * 4u));
    }
}

uint lut_scatter(uint sym, uint len, uint offset, uint tid) {
    uint m = group_match(len, tid);
    if (len != 0u) {
        g_lut_symbols[offset + countbits(m & lt_mask(tid))] = sym;
    }
    return m;
}

void lut_init(uint hlit, uint offsets, uint tid) {
    if (tid == 0u) g_tmp[0] = 0u;
    if (tid == 16u) g_tmp[16] = 0u;
    if (tid != 15u && tid != 31u) {
        g_tmp[tid + 1u] = offsets;
    }
    GroupMemoryBarrierWithGroupSync();

    [unroll]
    for (uint i = 0u; i < 256u / NUM_THREADS; ++i) {
        uint sym = i * NUM_THREADS + tid;
        uint len = get_4b(sym);
        uint m = lut_scatter(sym, len, g_tmp[len], tid);
        if (len != 0u && tid == firstbitlow(m)) {
            g_tmp[len] += countbits(m);
        }
        GroupMemoryBarrierWithGroupSync();
    }

    uint sym_tail = 8u * NUM_THREADS + tid;
    uint len_tail = (sym_tail < hlit) ? get_4b(sym_tail) : 0u;
    lut_scatter(sym_tail, len_tail, g_tmp[len_tail], tid);
    GroupMemoryBarrierWithGroupSync();

    uint dist_len = get_4b(tid + hlit);
    lut_scatter(tid, dist_len, 288u + g_tmp[16u + dist_len], tid);
    GroupMemoryBarrierWithGroupSync();
}

void decoder_init(uint counts, uint maxlen, uint tid) {
    g_dec_offsets[tid] = group_scan16_inclusive(counts, tid);
    g_tmp1[tid] = counts;
    GroupMemoryBarrierWithGroupSync();

    uint lane = tid & 15u;
    uint base_code = 0u;
    for (uint i = 1u; i < maxlen; ++i) {
        uint count = g_tmp1[(tid & 16u) + i];
        if (lane >= i) {
            base_code += count << (lane - i);
        }
    }

    uint tmp = (lane == 0u) ? 0u : (base_code << (32u - lane));
    g_dec_base_codes[tid] = (tmp < base_code || lane >= maxlen) ? 0xffffffffu : tmp;
    GroupMemoryBarrierWithGroupSync();
}

uint decoder_len4code(uint code, uint base_idx) {
    uint len = 1u;
    if (code >= g_dec_base_codes[7u + base_idx]) len = 8u;
    if (code >= g_dec_base_codes[len + 3u + base_idx]) len += 4u;
    if (code >= g_dec_base_codes[len + 1u + base_idx]) len += 2u;
    if (code >= g_dec_base_codes[len + base_idx]) len += 1u;
    return len;
}

uint decoder_id4code(uint code, uint len, uint base_idx) {
    uint i = len + base_idx - 1u;
    return g_dec_offsets[i] + ((code - g_dec_base_codes[i]) >> (32u - len));
}

uint decoder_decode(uint bits, out uint len, bool is_dist) {
    uint code = reversebits(bits);
    uint base_idx = is_dist ? 16u : 0u;
    len = decoder_len4code(code, base_idx);
    return g_lut_symbols[decoder_id4code(code, len, base_idx) + (is_dist ? 288u : 0u)];
}

uint get_histogram(uint cnt, uint len, uint tid) {
    g_tmp[tid] = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (len != 0u && tid < cnt) {
        InterlockedAdd(g_tmp[len], 1u);
    }
    GroupMemoryBarrierWithGroupSync();
    return g_tmp[tid & 15u];
}

uint read_len_codes(inout BitReader br, uint hclen, uint tid) {
    static const uint kLaneForId[32] = {
        3u, 17u, 15u, 13u, 11u, 9u, 7u, 5u, 4u, 6u, 8u, 10u, 12u, 14u, 16u, 18u,
        0u, 1u,  2u,  0u,  0u,  0u, 0u, 0u, 0u, 0u, 0u, 0u,  0u,  0u,  0u,  0u
    };
    uint len = br.read_bits(3u, tid, tid < hclen);
    len = group_shuffle(len, kLaneForId[tid], tid);
    len &= (tid < 19u) ? 0xfu : 0u;
    return len;
}

void update_histograms(uint len, int i, int n, int hlit) {
    int c0 = max(min(hlit - i, n), 0);
    if (c0 > 0) {
        InterlockedAdd(g_tmp[len], uint(c0));
    }
    int c1 = max(min(i + n - hlit, n), 0);
    if (c1 > 0) {
        InterlockedAdd(g_tmp[16u + len], uint(c1));
    }
}

uint unpack_code_lengths(inout BitReader br, uint hlit, uint hdist, uint hclen, uint tid) {
    uint len = read_len_codes(br, hclen, tid);
    uint cnts = get_histogram(19u, len, tid);
    decoder_init(cnts, 7u, tid);
    lut_scatter(tid, len, (len > 0u) ? g_dec_offsets[len - 1u] : 0u, tid);
    GroupMemoryBarrierWithGroupSync();

    uint count = hlit + hdist;
    uint base_offset = 0u;
    uint last_len = 0xffffffffu;

    g_code_lens[tid] = 0u;
    g_code_lens[tid + NUM_THREADS] = 0u;
    g_tmp[tid] = 0u;
    GroupMemoryBarrierWithGroupSync();

    static const uint kBase[4] = { 1u, 3u, 3u, 11u };
    static const uint kXlen[4] = { 0u, 2u, 3u, 7u };

    do {
        uint cl_len = 0u;
        uint bits = br.peek_n(14u);
        uint sym = decoder_decode(bits, cl_len, false);
        uint idx = (sym <= 15u) ? 0u : (sym - 15u);

        uint n = kBase[idx] + ((bits >> cl_len) & mask_bits(kXlen[idx]));
        uint lane = firstbithigh(group_vote(sym != 16u, tid) & lt_mask(tid));

        uint code_len = (sym > 16u) ? 0u : sym;
        uint prev_len = group_shuffle(code_len, (lane == 0xffffffffu) ? 0u : lane, tid);
        if (sym == 16u) {
            code_len = (lane == 0xffffffffu) ? last_len : prev_len;
        }

        last_len = group_broadcast(code_len, NUM_THREADS - 1u, tid);
        GroupMemoryBarrierWithGroupSync();

        base_offset = group_scan_exclusive(n, tid) + base_offset;
        if (base_offset < count && code_len != 0u) {
            update_histograms(code_len, int(base_offset), int(n), int(hlit));
            set_4b(code_len, n, base_offset);
        }

        br.eat(cl_len + kXlen[idx], tid, base_offset < count);
        base_offset = group_broadcast(base_offset + n, NUM_THREADS - 1u, tid);
        GroupMemoryBarrierWithGroupSync();
    } while (base_offset < count);

    GroupMemoryBarrierWithGroupSync();
    return g_tmp[tid];
}

void write_output(uint dst, uint offset, uint dist, uint length, uint byte_val, bool is_copy, uint tid) {
    dst += offset;
    if (!is_copy && length != 0u) {
        store_output_byte(dst, byte_val);
    }
    AllMemoryBarrierWithGroupSync();

    uint copy_mask = group_vote(is_copy, tid);
    while (copy_mask != 0u) {
        uint lane = firstbitlow(copy_mask);

        g_tmp1[tid] = dist;
        g_tmp2[tid] = length;
        g_tmp3[tid] = dst;
        GroupMemoryBarrierWithGroupSync();

        uint off = g_tmp1[lane];
        uint len = g_tmp2[lane];
        uint out_pos = g_tmp3[lane];

        for (uint i = tid; i < len; i += NUM_THREADS) {
            uint data = read_output_byte(out_pos + (i % off) - off);
            store_output_byte(out_pos + i, data);
        }
        AllMemoryBarrierWithGroupSync();

        copy_mask &= (copy_mask - 1u);
    }
}

uint translate_symbol(inout BitReader br, uint sym, uint len, uint bits, bool is_dist, uint tid, bool p) {
    static const uint kBaseDist[32] = {
        1u,    2u,    3u,    4u,    5u,    7u,    9u,    13u,
        17u,   25u,   33u,   49u,   65u,   97u,   129u,  193u,
        257u,  385u,  513u,  769u,  1025u, 1537u, 2049u, 3073u,
        4097u, 6145u, 8193u, 12289u, 16385u, 24577u, 32769u, 49153u
    };
    static const uint kBaseLength[31] = {
        0u,   3u,   4u,   5u,   6u,   7u,   8u,   9u,
        10u,  11u,  13u,  15u,  17u,  19u,  23u,  27u,
        31u,  35u,  43u,  51u,  59u,  67u,  83u,  99u,
        115u, 131u, 163u, 195u, 227u, 3u,   0u
    };
    static const uint kExtraDist[32] = {
        0u,  0u,  0u,  0u,  1u,  1u,  2u,  2u,
        3u,  3u,  4u,  4u,  5u,  5u,  6u,  6u,
        7u,  7u,  8u,  8u,  9u,  9u,  10u, 10u,
        11u, 11u, 12u, 12u, 13u, 13u, 14u, 14u
    };
    static const uint kExtraLength[31] = {
        0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
        0u, 1u, 1u, 1u, 1u, 2u, 2u, 2u,
        2u, 3u, 3u, 3u, 3u, 4u, 4u, 4u,
        4u, 5u, 5u, 5u, 5u, 16u, 0u
    };

    uint base_val = is_dist ? kBaseDist[sym] : ((sym >= 256u) ? kBaseLength[sym - 256u] : 1u);
    uint extra_n = is_dist ? kExtraDist[sym] : ((sym >= 256u) ? kExtraLength[sym - 256u] : 0u);

    br.eat(len + extra_n, tid, is_dist || p);
    return base_val + ((bits >> len) & mask_bits(extra_n));
}

uint compressed_block(inout BitReader br, uint hlit, uint counts, uint dst, uint tid) {
    decoder_init(counts, 15u, tid);
    lut_init(hlit, g_dec_offsets[tid], tid);

    uint len = 0u;
    uint sym = decoder_decode(br.peek_n(31u), len, false);
    uint eob = group_vote(sym == 256u, tid);
    bool oob = (eob & lt_mask(tid)) != 0u;

    uint value = translate_symbol(br, sym, len, br.peek_all(), false, tid, !oob);
    uint length = oob ? 0u : value;
    uint offset = group_scan_exclusive(length, tid);

    bool is_copy = sym > 256u;
    uint byte_val = sym;

    while (eob == 0u) {
        sym = decoder_decode(br.peek_n(31u), len, is_copy);
        eob = group_vote(sym == 256u, tid);
        oob = (eob & lt_mask(tid)) != 0u;

        value = translate_symbol(br, sym, len, br.peek_all(), is_copy, tid, !oob);
        write_output(dst, offset, value, length, byte_val, is_copy, tid);

        dst += group_broadcast(offset + length, NUM_THREADS - 1u, tid);
        GroupMemoryBarrierWithGroupSync();

        length = (is_copy || oob) ? 0u : value;
        offset = group_scan_exclusive(length, tid);

        is_copy = sym > 256u;
        byte_val = sym;
    }

    sym = decoder_decode(br.peek_n(31u), len, true);
    is_copy = is_copy && !oob;
    uint dist = translate_symbol(br, sym, len, br.peek_all(), is_copy, tid, false);
    write_output(dst, offset, dist, length, byte_val, is_copy, tid);

    uint res = dst + group_broadcast(offset + length, NUM_THREADS - 1u, tid);
    GroupMemoryBarrierWithGroupSync();
    return res;
}

uint uncompressed_block(inout BitReader br, uint dst, uint size, uint tid) {
    uint nrounds = size / NUM_THREADS;
    while (nrounds > 0u) {
        --nrounds;
        store_output_byte(dst + tid, br.read_bits(8u, tid, true));
        dst += NUM_THREADS;
    }
    uint rem = size % NUM_THREADS;
    if (rem != 0u) {
        uint b = br.read_bits(8u, tid, tid < rem);
        if (tid < rem) {
            store_output_byte(dst + tid, b);
        }
        dst += rem;
    }
    AllMemoryBarrierWithGroupSync();
    return dst;
}

uint fixed_code_lengths(uint tid) {
    g_code_lens[tid] = (tid < 18u) ? 0x88888888u : 0x99999999u;
    g_code_lens[tid + 32u] = (tid < 3u) ? 0x77777777u : ((tid < 4u) ? 0x88888888u : 0x55555555u);
    GroupMemoryBarrierWithGroupSync();
    return (tid == 7u) ? 24u : ((tid == 8u) ? 152u : ((tid == 9u) ? 112u : ((tid == 21u) ? 32u : 0u)));
}

void decompress_tile(TileJob job, uint tid) {
    BitReader br;
    br.init(job.inPos, tid);

    uint dst = job.outPos;
    uint words = (job.outSize + 3u) / 4u;
    for (uint i = tid; i < words; i += NUM_THREADS) {
        g_output.Store(dst + i * 4u, 0u);
    }
    AllMemoryBarrierWithGroupSync();

    bool done = false;
    do {
        uint header = group_broadcast(br.peek_all(), 0u, tid);
        GroupMemoryBarrierWithGroupSync();

        done = (header & 1u) != 0u;
        uint btype = extract_bits(header, 1u, 2u, 0u);
        br.eat(3u, tid, tid == 0u);

        uint counts = 0u;
        uint hlit = 288u;
        if (btype == 2u) {
            hlit = extract_bits(header, 3u, 5u, 257u);
            uint hdist = extract_bits(header, 8u, 5u, 1u);
            uint hclen = extract_bits(header, 13u, 4u, 4u);
            br.eat(14u, tid, tid == 0u);
            counts = unpack_code_lengths(br, hlit, hdist, hclen, tid);
            dst = compressed_block(br, hlit, counts, dst, tid);
        } else if (btype == 1u) {
            counts = fixed_code_lengths(tid);
            dst = compressed_block(br, 288u, counts, dst, tid);
        } else if (btype == 0u) {
            uint block_size = group_broadcast(br.read_bits(16u, tid, tid == 0u), 0u, tid);
            GroupMemoryBarrierWithGroupSync();
            dst = uncompressed_block(br, dst, block_size, tid);
        }
    } while (!done);
}

[shader("compute")]
[numthreads(NUM_THREADS, 1, 1)]
void main(uint3 group_id : SV_GroupID, uint3 local_id : SV_GroupThreadID) {
    uint job_off = group_id.x * 16u;
    TileJob job;
    job.inPos = g_jobs.Load(job_off + 0u);
    job.inSize = g_jobs.Load(job_off + 4u);
    job.outPos = g_jobs.Load(job_off + 8u);
    job.outSize = g_jobs.Load(job_off + 12u);

    decompress_tile(job, local_id.x);
}
