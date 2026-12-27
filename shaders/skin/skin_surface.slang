// Phase J-3 skin: light on the skin before scattering. The mesh has no UVs, so the tileable maps are projected
// along the three bind-space axes and stick to the body; lips, brows, lid margins and blood are painted from
// face landmarks in the same space.
#include "skin_common.slang"
#ifdef SKIN_WRINKLES
#include "skin_wrinkles.slang"
#endif
#ifdef SKIN_PORTRAIT
#include "skin_portrait.slang"
#endif

[shader("vertex")]
SurfaceOutput vs_surface(SurfaceInput i) {
    SurfaceOutput o;
    float4 world = mul(model, float4(i.position, 1.0f));
    o.position = mul(view_proj, world);
    o.position.z *= 1.0004f; // reversed Z: 0.4 mm closer per metre, so the G-Buffer's own depth passes
    o.world = world.xyz;
    o.normal = mul((float3x3)model, i.normal);
    SkinBind b = g_bind[i.vertex];
    o.bind = b.position_thickness;
    o.bind_normal = b.normal;
#ifdef SKIN_WRINKLES
    float side = smoothstep(-0.012f, 0.012f, o.bind.x);
    o.folds = float4(b.folds & 255u, (b.folds >> 8u) & 255u, (b.folds >> 16u) & 255u, b.folds >> 24u) / 255.0f * lerp(fold_right, fold_left, side);
    uint packed = fold.y > 0.0f ? g_tension[i.vertex] : 0u;
    o.tension = float2(packed & 0xFFFFu, packed >> 16u) * (0.5f / 65535.0f);
#endif
    return o;
}

// One layer of short tapered hairs: q.x along the lid or brow, q.y from root to tip, both in millimetres.
// `lean` = height over run of a hair, `pitch` = spacing, `rows` = distance between root rows.
float hair_strokes(float2 q, float lean, float pitch, float rows, float len, float seed) {
    float cover = 0.0f;
    float row = floor(q.y / rows);
    [unroll] for (int r = 0; r < 3; ++r) { // hairs of this root row and the two below reach here
        float k = row - float(r);
        float up = q.y - k * rows;
        float shift = hash21(float2(k + 71.0f, seed)) * pitch;
        float x = (q.x - up / lean + shift) / pitch;
        float cell = floor(x);
        float2 h = float2(hash21(float2(cell + 13.0f * k, seed + 1.0f)), hash21(float2(cell - 17.0f * k, seed + 2.0f)));
        float t = (up - (h.x - 0.5f) * rows) / (len * (0.6f + 0.7f * h.y)); // 0 root .. 1 tip
        float at = 0.5f + (h.x - 0.5f) * 0.6f + (h.y - 0.5f) * 0.5f * t;
        float w = max(fwidth(q.x) / pitch, 1e-3f);
        float half_w = 0.17f * saturate(1.0f - t * t);
        float line_ = saturate((half_w - abs(frac(x) - at)) / w + 0.5f) * saturate(2.0f * half_w / w + 0.1f);
        cover = max(cover, (t > 0.0f && t < 1.0f) ? line_ : 0.0f);
    }
    return cover;
}

Paint paint_face(float3 p, float3 n, float3 albedo) {
    Paint o;
    o.albedo = albedo;
    o.rough_scale = 1.0f;
    o.bump_scale = 1.0f;
    o.spec_scale = 1.0f;
    o.hair = 0.0f;
    float h = head.w;
    if (h <= 0.0f || p.y < head.y - 0.35f * h) return o;
    float s = h / 0.25f; // landmarks are sized for a 25 cm head
    float front = smoothstep(0.05f, 0.45f, n.z);

    // Blood: cheeks, nose, ears, chin.
    float side = p.x > 0.0f ? 1.0f : -1.0f;
    float eye_x = max(abs(eye[0].x), 0.02f * s);
    float eye_y = eye[0].w > 0.0f ? eye[0].y : nose.y + 0.035f * s;
    float3 cheek = float3(side * eye_x * 1.25f, lerp(eye_y, mouth.y, 0.5f), nose.z - 0.02f * s);
    float blood = 0.75f * blob(p, cheek, float3(0.020f, 0.017f, 0.03f) * s) + 0.7f * blob(p, nose.xyz, float3(0.014f, 0.012f, 0.02f) * s) +
                  0.35f * blob(p, chin.xyz, float3(0.018f, 0.012f, 0.02f) * s);
    float ear = smoothstep(0.066f * s, 0.076f * s, abs(p.x)) * step(head.y - 0.01f * s, p.y);
    blood = saturate(blood + 0.8f * ear) * detail.z;
    o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(1.08f, 0.76f, 0.72f), blood);
    // Forehead, nose, chin carry more oil.
    float oily = saturate(blob(p, nose.xyz + float3(0.0f, 0.012f, 0.0f) * s, float3(0.014f, 0.03f, 0.03f) * s) +
                          0.6f * blob(p, float3(0.0f, eye_y + 0.045f * s, nose.z - 0.02f * s), float3(0.035f, 0.02f, 0.04f) * s) +
                          0.4f * blob(p, chin.xyz, float3(0.014f, 0.012f, 0.02f) * s));
    o.rough_scale *= 1.0f - 0.35f * surface.w * oily;

    [unroll] for (uint k = 0; k < 2u; ++k) {
        if (eye[k].w <= 0.0f) continue;
        float2 d = p.xy - eye[k].xy;
        float out_x = d.x * (k == 0u ? 1.0f : -1.0f); // towards the temple
        float near_eye = front * step(abs(d.x), eye[k].w * 2.6f);
        // Thin skin around the eye: slightly darker and bluish red below it.
        float under = blob(p, float3(eye[k].x, eye[k].y - 0.013f * s, eye[k].z), float3(0.016f, 0.007f, 0.03f) * s);
        o.albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.90f, 0.80f, 0.84f), 0.55f * under * detail.z);
        // Lid margins: wet pink edge, then the lash roots.
        float inside = saturate(1.0f - pow(abs(d.x) / (eye[k].w * 1.06f), 6.0f));
        float up = (p.y - lid_y(lid_upper[k], d.x)) * 1000.0f / s, down = (lid_y(lid_lower[k], d.x) - p.y) * 1000.0f / s;
        float edge = min(abs(up), abs(down));
        float depth_ok = step(eye[k].z - 0.011f * s, p.z);
        o.albedo = lerp(o.albedo, float3(0.42f, 0.17f, 0.14f), 0.6f * inside * depth_ok * saturate(1.0f - edge / 0.5f));
        // Lashes seen from the front lie over the lid: a dark root line and short strokes fanning outwards.
        float fan = clamp(d.x / eye[k].w, -1.0f, 1.0f);
        float roots = saturate(1.35f - abs(up - 0.2f) / 1.0f);
        float strokes = up > 0.0f && up < 2.8f ? hair_strokes(float2(d.x * 1000.0f / s * (fan < 0.0f ? -1.0f : 1.0f), up), 0.9f / max(abs(fan), 0.08f), 0.40f, 0.8f, 1.7f, 5.0f + float(k)) * smoothstep(2.6f, 1.0f, up) : 0.0f;
        float low = 0.45f * saturate(1.0f - abs(down - 0.35f) / 0.6f);
        float lash = pow(inside, 0.5f) * depth_ok * scatter.w * max(max(roots, 0.85f * strokes), low);
        o.hair = max(o.hair, saturate(lash));
        o.spec_scale *= 1.0f - 0.9f * saturate(lash);
        // Brow: an arc over the eye, thick near the nose and thin at the temple.
        float along = (out_x + eye[k].w * 1.12f) / (eye[k].w * 2.55f);
        if (near_eye > 0.0f && along > -0.02f && along < 1.02f) {
            float arc = 0.0165f * s + 0.0062f * s * sin(saturate(along) * 2.2f) - 0.0045f * s * smoothstep(0.62f, 1.0f, along);
            float v = (d.y - arc) / s * 1000.0f;
            float half_w = lerp(3.3f, 0.7f, smoothstep(0.3f, 1.0f, along)) * smoothstep(-0.08f, 0.2f, along);
            float q = along * eye[k].w * 2.55f * 1000.0f / s;
            float ragged = 1.5f * (noise3(float3(q * 0.9f, v * 0.5f, 3.0f + float(k))) - 0.5f);
            float inside_brow = smoothstep(-0.9f, 0.7f, half_w - abs(v) + ragged);
            float lean = lerp(2.2f, 0.32f, smoothstep(0.0f, 0.55f, along)); // upright near the nose, lying down at the temple
            float dir = v > 0.0f ? 0.8f : 1.15f;                             // upper hairs lie flatter
            float2 b = float2(q, v + 9.0f);
            float hairs = max(hair_strokes(b, lean * dir, 0.50f, 1.3f, 3.0f, 3.0f + float(k)), 0.85f * hair_strokes(b + 0.4f, lean * 1.25f, 0.62f, 1.7f, 3.4f, 11.0f + float(k)));
            float body = smoothstep(0.0f, 0.3f, along) * smoothstep(1.0f, 0.75f, along); // fuller in the middle
            float cover = inside_brow * (0.42f * body + (0.62f + 0.36f * body) * hairs) * smoothstep(1.02f, 0.9f, along);
            cover *= brow.w * front;
            o.hair = max(o.hair, cover);
            o.spec_scale *= 1.0f - 0.5f * cover;
        }
    }
    // Lips: vermilion between two curves around the mouth line, with a cupid's bow.
    if (mouth.w > 0.0f) {
        float x = (p.x - mouth.x) / (mouth.w * 0.98f);
        float taper = pow(saturate(1.0f - x * x), 0.62f);
        float y = (p.y - mouth.y) * 1000.0f / s;
        float bow = 1.0f - 0.16f * exp(-x * x * 90.0f) + 0.05f * exp(-pow((abs(x) - 0.2f) * 7.0f, 2.0f));
        float top = 7.4f * taper * bow, bottom = 8.6f * pow(saturate(1.0f - x * x), 0.8f);
        float wobble = 0.35f * (noise3(p * 900.0f) - 0.5f);
        float m = smoothstep(0.55f, -0.75f, y - top + wobble) * smoothstep(0.55f, -0.75f, -y - bottom + wobble);
        m *= smoothstep(0.04f, 0.22f, taper) * smoothstep(-0.2f, 0.25f, n.z) * lips.w * step(mouth.z - 0.03f * s, p.z);
        // Fine vertical folds.
        float fold = noise3(float3(p.x * 1500.0f + 0.6f * noise3(p * 500.0f), p.y * 130.0f, 3.0f));
        o.albedo = lerp(o.albedo, lips.rgb * (0.9f + 0.2f * fold), m);
        o.rough_scale *= lerp(1.0f, 0.68f + 0.2f * fold, m);
        o.bump_scale *= lerp(1.0f, 0.45f, m);
        o.spec_scale *= lerp(1.0f, 1.25f, m);
    }
    return o;
}

[shader("fragment")]
SkinTargets fs_skin(SurfaceOutput i) {
    float3 V = view_vector(i.world);
    float3 N0 = normalize(i.normal);
    if (dot(N0, V) < -0.35f) N0 = -N0; // inside of the mouth bag and sockets
    float3 p = i.bind.xyz;
    float3 bn = normalize(i.bind_normal);

    // Triplanar maps. Offsets decorrelate the three projections.
    float3 w = pow(abs(bn), 4.0f);
    w /= w.x + w.y + w.z;
    float3 q = p * detail.x;
    float2 uv[3] = {q.zy + 0.31f, q.xz + 0.57f, q.xy};
    float3 colour = 0.0f;
    float gray = 0.0f;
    float3 slope = 0.0f; // height gradient in bind space
    float len = 0.0f;
    [unroll] for (uint k = 0; k < 3u; ++k) {
        float wk = k == 0u ? w.x : (k == 1u ? w.y : w.z);
        colour += wk * g_color_map.Sample(g_repeat, uv[k]).rgb;
        gray += wk * g_gray_map.Sample(g_repeat, uv[k]).r;
        float3 t = g_normal_map.Sample(g_repeat, uv[k]).xyz * 2.0f - 1.0f;
        len += wk * length(t);
        float2 g = -t.xy / max(t.z, 0.2f);
        g.y = -g.y; // image rows run against v
        slope += wk * (k == 0u ? float3(0.0f, g.y, g.x) : (k == 1u ? float3(g.x, 0.0f, g.y) : float3(g.x, g.y, 0.0f)));
    }
    // The maps vary around their mean (porcelain_tiles.py prints it), so any skin tone keeps their detail.
    const float3 kMean = float3(0.7146f, 0.5861f, 0.5216f);
    float3 ratio = colour / kMean; // the sampler decodes sRGB
    float3 albedo = tone.rgb * pow(max(ratio, 0.05f), tone.w);
    float blotch = noise3(p * 38.0f) + 0.5f * noise3(p * 91.0f) - 0.75f;
    albedo *= 1.0f + detail.y * blotch * float3(0.09f, 0.17f, 0.19f);
#ifdef SKIN_PORTRAIT
    Paint face = paint_portrait(p, bn, albedo);
#else
#ifdef SKIN_PORTRAIT
    Paint face = paint_portrait(p, bn, albedo);
#else
    Paint face = paint_face(p, bn, albedo);
#endif
#endif
    albedo = clamp(face.albedo, 0.005f, 0.9f);

    // Bump from the slope without tangents (Mikkelsen 2010, surface gradient from screen derivatives).
    float3 dpx = ddx(i.world), dpy = ddy(i.world);
    float strength = surface.z * face.bump_scale;
#ifdef SKIN_WRINKLES
    Fold crease = fold_at(p, i.folds, i.tension);
    strength *= crease.relief;
#endif
    float dhx = dot(slope, ddx(p)) * strength, dhy = dot(slope, ddy(p)) * strength;
#ifdef SKIN_WRINKLES
    dhx += ddx(crease.height);
    dhy += ddy(crease.height);
#endif
#ifdef SKIN_PORTRAIT
    dhx += ddx(face.height);
    dhy += ddy(face.height);
#endif
#ifdef SKIN_PORTRAIT
    dhx += ddx(face.height);
    dhy += ddy(face.height);
#endif
    float3 r1 = cross(dpy, N0), r2 = cross(N0, dpx);
    float det = dot(dpx, r1);
    float3 N = normalize(abs(det) * N0 - (det < 0.0f ? -1.0f : 1.0f) * (dhx * r1 + dhy * r2) + N0 * 1e-12f);
    if (dot(N, V) < 0.02f) N = normalize(N + V * (0.02f - dot(N, V)));

    // Bright spots of the gray map are ridges that catch light: smoother. Mips that average the relief widen the lobe.
    float rough = clamp((surface.x - surface.y * (gray - 0.5638f)) * face.rough_scale, 0.12f, 1.0f);
    float lost = saturate(1.0f / max(len, 0.5f) - 1.0f) * strength;
    rough = saturate(sqrt(rough * rough + min(lost, 0.12f)));
#ifdef SKIN_WRINKLES
    rough = saturate(rough + crease.rough);
#endif
    float rough2 = rough * 0.62f;
    float f0 = detail.w * face.spec_scale;

    float ao = ambient_occlusion(i.position.xy);
#ifdef SKIN_WRINKLES
    ao *= crease.open;
#endif
    float spin = 6.2831853f * frame_noise(i.position.xy);
    float NdV = max(dot(N, V), 1e-3f);
    // Light leaking through thin parts (Jimenez et al. 2010): the scattering profile over the thickness.
    float mm = i.bind.w * 1000.0f / max(scatter.z, 0.1f);
    float d2 = -mm * mm;
    float3 through = float3(0.233f, 0.455f, 0.649f) * exp(d2 / 0.0064f) + float3(0.1f, 0.336f, 0.344f) * exp(d2 / 0.0484f) +
                     float3(0.118f, 0.198f, 0.0f) * exp(d2 / 0.187f) + float3(0.113f, 0.007f, 0.007f) * exp(d2 / 0.567f) +
                     float3(0.358f, 0.004f, 0.0f) * exp(d2 / 1.99f) + float3(0.078f, 0.0f, 0.0f) * exp(d2 / 7.41f);
    through *= scatter.y;

    float3 diffuse = 0.0f, spec = 0.0f, back = 0.0f;
    uint count = min(uint(csm_params.z), kMaxSkinLights);
    for (uint l = 0; l < count; ++l) {
        LightSample s = get_light(l, i.world);
        float ndl = dot(N, s.dir), flat_ndl = dot(N0, s.dir);
        if (ndl > 0.0f && flat_ndl > -0.1f) {
            float vis = s.sun ? sun_shadow(i.world, N0, max(flat_ndl, 0.05f), spin) : 1.0f;
            float3 e = s.energy * (ndl * vis * saturate(1.0f + 10.0f * flat_ndl));
#ifdef SKIN_WRINKLES
            e *= lerp(crease.open, 1.0f, ndl); // slanted light does not reach the bottom of a fold
#endif
            float f = schlick(max(dot(normalize(V + s.dir), V), 0.0f), f0);
            diffuse += e * (1.0f - f) / PI;
            spec += e * f * lerp(ggx_lobe(N, V, s.dir, rough), ggx_lobe(N, V, s.dir, rough2), 0.18f);
        }
        float wrap = saturate(0.3f - flat_ndl);
        if (wrap > 0.0f && max(through.x, through.y) > 1e-3f) {
            float vis = s.sun ? sun_shadow(i.world - N0 * (i.bind.w + 0.004f), -N0, max(-flat_ndl, 0.05f), spin) : 1.0f;
            back += s.energy * through * (wrap * vis / PI);
        }
    }
    float4 irr = g_irradiance.SampleLevel(g_clamp, N, 0.0f);
    float2 dfg = g_brdf_lut.SampleLevel(g_clamp, float2(NdV, rough), 0.0f);
    float3 R = reflect(-V, N);
    float env = f0 * dfg.x + dfg.y;
    diffuse += irr.rgb * multi_bounce_ao(ao, albedo) * (camera.w * (1.0f - env));
    float so = compute_specular_occlusion(NdV, ao, rough) * saturate(1.0f + 1.2f * dot(R, N0));
    spec += g_prefilter.SampleLevel(g_clamp, R, rough * csm_params.w).rgb * irr.a * (env * so * camera.w);

    SkinTargets o;
    float3 root = sqrt(albedo);
#ifdef SKIN_PORTRAIT
    float3 rest = root * (1.0f - face.hair);
#else
#ifdef SKIN_PORTRAIT
    float3 rest = root * (1.0f - face.hair);
#else
    float3 rest = lerp(root, min(brow.rgb / root, 1.0f), face.hair);
#endif
#endif
    o.diffuse = float4((diffuse + back) * root, view_depth(i.world));
    if (scatter.x <= 0.0f) o.diffuse.a = -o.diffuse.a;
    o.specular = float4(spec, 1.0f);
    o.albedo = float4(rest, 1.0f);
    return o;
}
