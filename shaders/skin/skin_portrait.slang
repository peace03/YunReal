// Phase J-4 colour of a face (SKIN_PORTRAIT): soft zones of blood, eyelid creases and lips with a gradient, painted in
// bind space from the landmarks and the sampled lid margins. Replaces paint_face of skin_surface.slang; the brows are
// strands (skin_lashes.slang), only their soft shade on the skin is drawn here.
#ifndef YUNREAL_SKIN_PORTRAIT_SLANG
#define YUNREAL_SKIN_PORTRAIT_SLANG

float gauss1(float x, float w) { return exp(-x * x / (w * w)); }

void paint_lips(inout Paint o, float3 p, float3 n, float s) {
    float x = (p.x - mouth.x) / mouth.w, ax = abs(x);
    float y = (p.y - mouth.y) * 1000.0f / s;
    float open = saturate(1.0f - x * x);
    // Cupid's bow over a full lower lip; both close softly at the corners.
    float top = 7.6f * pow(open, 0.72f) * (1.0f - 0.17f * gauss1(x, 0.12f) + 0.05f * gauss1(ax - 0.24f, 0.13f));
    float bottom = 8.8f * pow(open, 0.62f);
    float edge = y > 0.0f ? top : bottom;
    float wobble = 0.5f * (noise3(p * 700.0f) - 0.5f);
    float soft = lerp(0.6f, 1.5f, lip_paint.x);
    float m = smoothstep(soft, -soft, abs(y) - edge + wobble) * smoothstep(1.03f, 0.9f, ax);
    m *= smoothstep(-0.2f, 0.25f, n.z) * step(mouth.z - 0.03f * s, p.z);
    if (m <= 0.001f) return;
    float depth = saturate(abs(y) / max(edge, 0.5f)); // 0 at the mouth line, 1 at the border
    float strength = lips.w * lerp(1.0f, lerp(1.08f, 0.62f, smoothstep(0.1f, 1.0f, depth)), lip_paint.x);
    float lines = noise3(float3(p.x * 1150.0f / s + 1.2f * noise3(p * 420.0f), y * 0.16f, 3.0f));
    float fine = noise3(float3(p.x * 2300.0f / s, y * 0.3f, 9.0f));
    float3 inner_c = lips.rgb * lerp(1.0f, 0.80f, lip_paint.x), outer_c = lerp(lips.rgb, o.albedo, 0.22f * lip_paint.x);
    float3 colour = lerp(inner_c, outer_c, smoothstep(0.05f, 0.95f, depth)) * (0.90f + 0.20f * lines);
    colour *= 1.0f - 0.35f * gauss1(y, 0.8f);
    o.albedo = lerp(o.albedo, colour, saturate(m * strength));
    o.height += m * lip_paint.y * (0.00032f * (lines - 0.5f) + 0.00010f * (fine - 0.5f));
    o.rough_scale *= lerp(1.0f, lerp(0.86f, 0.50f, lip_paint.z) + 0.16f * lines, m);
    o.bump_scale *= lerp(1.0f, 0.25f, m);
    o.spec_scale *= lerp(1.0f, 1.0f + 0.7f * lip_paint.z, m) * (1.0f - 0.9f * gauss1(y, 1.5f)); // no wet glint in the seam
}

// Height of the natural hairline over the head joint (share of the way to the crown) by the angle from the front:
// kHairline of hair_scalp.cpp.
float hairline(float azimuth) {
    static const float2 key[11] = {float2(0, 0.69), float2(22, 0.70), float2(40, 0.72), float2(55, 0.60), float2(68, 0.44), float2(80, 0.17),
                                   float2(92, 0.22), float2(103, 0.42), float2(120, 0.12), float2(145, -0.10), float2(180, -0.17)};
    float v = key[10].y;
    [unroll] for (int i = 9; i >= 0; --i) {
        if (azimuth <= key[i + 1].x) v = lerp(key[i].y, key[i + 1].y, smoothstep(key[i].x, key[i + 1].x, azimuth));
    }
    return v;
}

Paint paint_portrait(float3 p, float3 n, float3 albedo) {
    Paint o;
    o.albedo = albedo;
    o.rough_scale = 1.0f;
    o.bump_scale = 1.0f;
    o.spec_scale = 1.0f;
    o.hair = 0.0f;
    o.height = 0.0f;
    float h = head.w;
    if (h <= 0.0f || p.y < head.y - 0.35f * h) return o;
    float s = h / 0.25f;
    float front = smoothstep(0.05f, 0.45f, n.z);
    float eye_x = max(abs(eye[0].x), 0.02f * s), half_eye = max(eye[0].w, 0.01f * s);
    float eye_y = eye[0].w > 0.0f ? eye[0].y : nose.y + 0.035f * s;
    float ax = abs(p.x);

    // Blood under the skin: a wide apple of the cheek that runs over the nose, the rim under the eyes, tip and chin.
    float vary = 0.75f + 0.5f * noise3(p * 60.0f);
    float2 c = float2(ax - eye_x * 1.16f, p.y - (eye_y - 0.0255f * s)) / s;
    c = float2(c.x * 0.94f + c.y * 0.34f, c.y * 0.94f - c.x * 0.34f); // rises towards the temple
    float zone = 1.0f * exp(-dot(c / float2(0.025f, 0.0135f), c / float2(0.025f, 0.0135f))) * front;
    zone += 0.55f * blob(p, nose.xyz + float3(0.0f, 0.001f, 0.0f) * s, float3(0.017f, 0.011f, 0.02f) * s);
    zone += 0.20f * gauss1((p.y - nose.y - 0.016f * s) / s, 0.012f) * gauss1(p.x / s, 0.017f) * front;
    zone += 0.26f * blob(p, chin.xyz + float3(0.0f, 0.004f, 0.0f) * s, float3(0.014f, 0.009f, 0.02f) * s);
    zone += 0.24f * exp(-pow((p.x - mouth.x) / (0.034f * s), 2.0f) - pow((p.y - mouth.y - 0.003f * s) / (0.019f * s), 2.0f)) * front;
    float ear = smoothstep(0.064f * s, 0.074f * s, ax) * smoothstep(eye_y + 0.014f * s, eye_y - 0.006f * s, p.y) * step(head.y - 0.02f * s, p.y);
    zone += 0.55f * ear;

    float oily = saturate(blob(p, nose.xyz + float3(0.0f, 0.012f, 0.0f) * s, float3(0.012f, 0.028f, 0.03f) * s) +
                          0.45f * blob(p, float3(0.0f, eye_y + 0.045f * s, nose.z - 0.02f * s), float3(0.035f, 0.02f, 0.04f) * s));
    o.rough_scale *= 1.0f - 0.35f * surface.w * oily;

    [unroll] for (uint k = 0; k < 2u; ++k) {
        if (eye[k].w <= 0.0f) continue;
        float2 d = p.xy - eye[k].xy;
        float out_ = d.x * (k == 0u ? 1.0f : -1.0f) / eye[k].w; // -1 inner corner .. 1 outer corner
        if (abs(out_) > 2.2f || p.z < eye[k].z - 0.03f * s) continue;
        float up = (p.y - lid_margin(k, true, d.x)) * 1000.0f / s, down = (lid_margin(k, false, d.x) - p.y) * 1000.0f / s;
        float along = smoothstep(-1.25f, -0.75f, out_) * smoothstep(1.45f, 0.95f, out_);
        // Under the eye: rosy, thin skin over a soft roll, a faint shade below it.
        zone += 0.34f * along * smoothstep(0.0f, 1.5f, down) * smoothstep(9.0f, 3.0f, down);
        o.albedo *= 1.0f - 0.05f * along * gauss1(down - 6.4f, 1.8f) * float3(0.6f, 1.0f, 0.9f);
        // Upper lid: warm up to the crease, the crease itself a soft dark line that ends in a wing.
        if (lid_paint.y > 0.0f && up > -0.5f) {
            float fold_at = lid_paint.y * 1000.0f / s * lerp(0.42f, 1.0f, smoothstep(-1.05f, -0.2f, out_)) * lerp(1.0f, 1.12f, saturate(out_));
            float reach = smoothstep(-1.12f, -0.75f, out_) * smoothstep(1.36f, 0.95f, out_);
            float lid = reach * smoothstep(fold_at + 3.5f, fold_at - 0.6f, up) * lid_paint.x;
            o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.86f, 0.70f, 0.66f), lid);
            float px = max(fwidth(up), 0.02f);
            float line_ = reach * gauss1(up - fold_at, max(0.34f, px)) * min(1.0f, 0.34f / px);
            o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.50f, 0.36f, 0.33f), line_ * lid_paint.z);
        }
        // Thin shaded skin beside the inner corner: warmer and lighter, or the socket reads as a bruise.
        float2 nook = float2((out_ + 1.18f) * eye[k].w, d.y - 0.003f * s) / (float2(0.007f, 0.010f) * s);
        o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(1.24f, 1.08f, 1.10f), exp(-dot(nook, nook)) * smoothstep(-0.2f, 0.6f, max(up, down)));
        // Wet pink rim, then the roots of the lashes as one soft dark line that thickens to the temple.
        float inside = saturate(1.0f - pow(abs(out_) / 1.05f, 8.0f)), at_lid = step(eye[k].z - 0.013f * s, p.z);
        float rim = saturate(1.0f - min(abs(up), abs(down)) / 0.55f) * inside * at_lid;
        o.albedo = lerp(o.albedo, float3(0.50f, 0.22f, 0.18f), 0.65f * rim);
        o.rough_scale *= 1.0f - 0.55f * rim * wet.y;
        float thick = lerp(0.5f, 1.15f, smoothstep(-0.9f, 0.9f, out_));
        float roots = smoothstep(thick + 0.45f, thick - 0.25f, up) * step(-0.8f, up);
        float low = 0.30f * smoothstep(-0.2f, 0.9f, out_) * saturate(1.0f - abs(down - 0.3f) / 0.5f);
        o.hair = max(o.hair, inside * at_lid * saturate(scatter.w * max(roots, low)));
        // Soft shade of the brow under its strands.
        float t = (d.x * (k == 0u ? 1.0f : -1.0f) - brow_line[k].x) / max(brow_line[k].y - brow_line[k].x, 1e-4f);
        if (t > -0.1f && t < 1.1f) {
            float mid = brow_line[k].z + wet.w * t + brow_shape.w * sin(3.14159f * saturate(t / 1.3f)) - 1.2f * wet.z * smoothstep(0.6f, 1.05f, t);
            float half_w = brow_line[k].w * lerp(0.62f, 1.0f, smoothstep(0.0f, 0.25f, t)) * (1.0f - 0.8f * smoothstep(0.5f, 1.0f, t));
            float body = smoothstep(-0.06f, 0.28f, t) * smoothstep(1.05f, 0.8f, t) * smoothstep(half_w + 0.0012f * s, half_w - 0.0016f * s, abs(d.y - mid));
            o.albedo = lerp(o.albedo, brow_shape.rgb * 1.6f, saturate(body * lip_paint.w * front));
        }
    }
    // Nostrils: the mesh only has shallow dents there.
    float2 hole = float2(ax - 0.0058f * s, p.y - (nose.y - 0.0098f * s)) / (float2(0.0042f, 0.0021f) * s);
    float dark = exp(-dot(hole, hole)) * step(nose.z - 0.024f * s, p.z) * smoothstep(0.25f, -0.35f, n.y);
    o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.13f, 0.085f, 0.08f), dark);
    zone = saturate(zone * vary) * flush.w;
    o.albedo = lerp(o.albedo, o.albedo * lerp(float3(1.0f, 1.0f, 1.0f), flush.rgb / max(flush.r, 0.05f), 0.72f), zone);
    if (mouth.w > 0.0f) {
        paint_lips(o, p, n, s);
        // The mouth bag behind the lips: dark wet flesh instead of face skin.
        float mx = abs(p.x - mouth.x) / mouth.w, behind = (mouth.z - p.z) / s - 0.010f * mx * mx, off = abs(p.y - mouth.y) / s;
        float inside = smoothstep(0.2f, -0.2f, n.z) * smoothstep(0.003f, 0.007f, behind) * step(p.y, mouth.y + 0.012f * s) * step(mouth.y - 0.026f * s, p.y);
        inside = max(inside, smoothstep(0.009f + 0.008f * mx * mx, 0.012f + 0.008f * mx * mx, behind) * smoothstep(0.022f, 0.018f, off));
        // The bag is wider than the lips: its walls face the middle, cheeks never do.
        float wall = smoothstep(0.05f, -0.2f, n.x * sign(p.x - mouth.x)) * smoothstep(1.9f, 1.7f, mx) * smoothstep(0.007f, 0.012f, (mouth.z - p.z) / s) * smoothstep(0.026f, 0.022f, off);
        float deep = smoothstep(1.0f, 0.85f, mx) * max(inside, max(smoothstep(0.012f, 0.018f, behind) * smoothstep(0.015f, 0.011f, off),
                                                       smoothstep(0.006f, 0.010f, behind) * smoothstep(0.008f, 0.005f, off)));
        deep = max(deep, wall);
        float2 side = float2(ax - mouth.w - 0.003f * s, p.y - mouth.y + 0.004f * s) / (float2(0.008f, 0.009f) * s);
        o.spec_scale *= 1.0f - 0.6f * exp(-dot(side, side));
        o.albedo = lerp(o.albedo, float3(0.10f, 0.022f, 0.02f), deep);
    }
    if (scalp.x > 0.0f) { // the roots of worn hair
        float3 d = p - float3(head.x, head.y, scalp.z);
        float over = ((p.y - head.y) / scalp.y - scalp.w - hairline(abs(atan2(d.x, d.z)) * 57.29578f)) * scalp.y;
        float fine = 0.75f + 0.5f * noise3(p * 1400.0f);
        o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), brow_shape.rgb * 3.0f, scalp.x * smoothstep(0.0f, 0.014f, over) * min(fine, 1.0f));
        o.spec_scale *= 1.0f - 0.7f * scalp.x * smoothstep(0.0f, 0.014f, over);
    }
    return o;
}
#endif
