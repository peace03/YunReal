// Phase J-3 eyes: sclera and a procedural iris behind a refracting cornea, tear-film highlight, and the
// shadow and occlusion of the lids from their fitted margins. Drawn on a sphere cap; no texture.
#include "skin_common.slang"

float3 rotate_gaze(float3 v, float sign_) {
    float cy = cos(gaze.x), sy = sin(gaze.x) * sign_, cp = cos(gaze.y), sp = sin(gaze.y) * sign_;
    if (sign_ > 0.0f) { // gaze frame -> bind
        float3 a = float3(v.x, v.y * cp + v.z * sp, v.z * cp - v.y * sp);
        return float3(a.x * cy + a.z * sy, a.y, a.z * cy - a.x * sy);
    }
    float3 a = float3(v.x * cy + v.z * sy, v.y, v.z * cy - v.x * sy);
    return float3(a.x, a.y * cp + a.z * sp, a.z * cp - a.y * sp);
}

float ring(float x, float c, float w) { return exp(-(x - c) * (x - c) / (w * w)); }

// Iris reflectance at polar position r (0 pupil .. 1 limbus).
float3 iris_colour(float2 q, float r, float side) {
    float a = atan2(q.y, q.x);
    float2 u = float2(cos(a), sin(a));
    float s0 = eye_look.z * 17.0f + side * 31.0f;
    // Radial fibres: noise stretched along the radius, slightly wavy.
    float wave = 0.10f * noise3(float3(u * 3.0f, r * 3.0f + s0));
    float2 v = float2(cos(a + wave), sin(a + wave));
    float fibre = noise3(float3(v * 24.0f, r * 1.6f + s0)) * 0.55f + noise3(float3(v * 55.0f, r * 3.5f + s0)) * 0.45f;
    float crypt = smoothstep(0.62f, 0.9f, noise3(float3(v * 6.0f, r * 5.0f + s0 + 9.0f)));
    float frill = 0.36f + 0.05f * noise3(float3(u * 9.0f, s0)); // collarette
    float3 c = lerp(iris_inner.rgb, iris.rgb, smoothstep(frill - 0.1f, frill + 0.24f, r));
    c *= 0.55f + 0.95f * fibre * fibre + 0.25f * ring(r, frill, 0.05f);
    c *= 1.0f - 0.45f * crypt;
#ifdef SKIN_PORTRAIT
    c *= 1.0f - 0.92f * lid_paint.w * smoothstep(0.62f, 0.95f, r);
#else
    c *= 1.0f - 0.88f * smoothstep(0.70f, 0.98f, r); // limbal ring
#endif
    return c;
}

#ifdef SKIN_PORTRAIT
// Phase J-4b: teeth and gums share the mesh of the eyes. Little light reaches them past the lips.
SkinTargets shade_teeth(SurfaceOutput i) {
    float s = head.w / 0.25f;
    float3 q = (i.bind.xyz - mouth.xyz) * 1000.0f / s; // mm from the mouth line
    float up = q.y > -1.3f ? q.y + 1.0f : -1.6f - q.y;  // from the biting edge to the gum
    float3 V = view_vector(i.world), N = normalize(i.normal);
    float gum = smoothstep(7.4f, 8.2f, up);
    float grain = noise3(i.bind.xyz * float3(1500.0f, 260.0f, 1500.0f) / s);
    float3 enamel = lerp(float3(0.66f, 0.62f, 0.55f), float3(0.60f, 0.51f, 0.39f), smoothstep(3.0f, 8.0f, up)) * (0.96f + 0.08f * grain);
    enamel = lerp(float3(0.56f, 0.56f, 0.55f), enamel, smoothstep(0.0f, 2.2f, up)); // glassy edge
    float3 albedo = lerp(enamel, float3(0.42f, 0.13f, 0.12f), gum);
    // The opening of the mouth lights the front teeth; the arch falls into the dark to the sides and up under the lip.
    float deep = max(-q.z - 6.5f, 0.0f);
    float light = lerp(0.10f, 1.0f, scalp.y) * exp(-deep / 15.0f) * lerp(1.0f, 0.55f, smoothstep(2.0f, 9.0f, up));
    float rough = lerp(0.18f, 0.35f, gum), ao = ambient_occlusion(i.position.xy);
    float spin = 6.2831853f * frame_noise(i.position.xy);
    float3 diffuse = 0.0f, spec = 0.0f;
    uint count = min(uint(csm_params.z), kMaxSkinLights);
    for (uint l = 0; l < count; ++l) {
        LightSample ls = get_light(l, i.world);
        float ndl = dot(N, ls.dir), wrap = saturate((ndl + 0.35f) / 1.8225f);
        if (wrap <= 0.0f) continue;
        float vis = ls.sun ? sun_shadow(i.world, N, max(ndl, 0.05f), spin) : 1.0f;
        diffuse += ls.energy * (vis * wrap / PI);
        if (ndl > 0.0f) spec += ls.energy * (vis * ndl * schlick(max(dot(normalize(V + ls.dir), V), 0.0f), 0.045f) * min(ggx_lobe(N, V, ls.dir, rough), 60.0f));
    }
    float4 irr = g_irradiance.SampleLevel(g_clamp, N, 0.0f);
    diffuse += irr.rgb * (ao * camera.w);
    SkinTargets o;
    o.diffuse = float4(diffuse * albedo * light, -view_depth(i.world));
    o.specular = float4(spec * light * light, 1.0f);
    o.albedo = float4(1.0f, 1.0f, 1.0f, 1.0f);
    return o;
}
#endif

[shader("fragment")]
SkinTargets fs_eye(SurfaceOutput i) {
#ifdef SKIN_PORTRAIT
    if (head.w > 0.0f && i.bind.y < mouth.y + 0.022f * head.w / 0.25f) return shade_teeth(i);
#endif
    uint k = distance(i.bind.xyz, ball[0].xyz) < distance(i.bind.xyz, ball[1].xyz) || ball[1].w <= 0.0f ? 0u : 1u;
    float3 p = i.bind.xyz - ball[k].xyz;
    float radius = ball[k].w;
    float3 bn = normalize(i.bind_normal);
    float3 V = view_vector(i.world);
    float3 N0 = normalize(i.normal);

    // The cap is rigid to the head: world <-> bind through the model matrix.
    float3x3 rot = (float3x3)model;
    float3 vb = normalize(mul(transpose(rot), V));
    float3 pg = rotate_gaze(p, -1.0f), vg = rotate_gaze(vb, -1.0f);
    float ri = iris.w;
    float rho = length(pg.xy);
    float limbus = pg.z > 0.0f ? smoothstep(ri * 1.10f, ri * 0.90f, rho) : 0.0f;

    // Cornea: its smaller radius (7.8 mm) bends the normal of the tear film inside the limbus.
    float3 ng = normalize(pg);
    float bulge = saturate(radius / 0.0078f - 1.0f) * smoothstep(ri * 1.15f, ri * 0.75f, rho);
    float3 cornea = normalize(float3(ng.xy * (1.0f + bulge), ng.z));
    float3 N = normalize(mul(rot, rotate_gaze(cornea, 1.0f)));
    if (dot(N, V) < 0.02f) N = normalize(N + V * (0.02f - dot(N, V)));

    // Iris plane behind the cornea, seen through it (n = 1.376).
    float depth = 0.0026f * (1.0f - 0.65f * saturate(rho * rho / (ri * ri)));
    float3 t = refract(-vg, cornea, 1.0f / 1.376f);
    float2 q = (pg.xy + t.xy / max(-t.z, 0.25f) * depth) / ri;
    float r = length(q);
    float pupil = iris_inner.w;
    float3 iris_c = iris_colour(q, saturate((r - pupil) / max(1.0f - pupil, 0.1f)), float(k));
    float aa = max(fwidth(r), 0.02f);
    iris_c = lerp(float3(0.0015f, 0.0015f, 0.0015f), iris_c, smoothstep(pupil - aa, pupil + aa + 0.03f, r));

    // Sclera: warmer towards the corners, with veins that thin out before the iris.
    float2 d = i.bind.xy - eye[k].xy;
    float corner = saturate(abs(d.x) / max(eye[k].w, 1e-3f));
    float inner = saturate(d.x * (k == 0u ? -1.0f : 1.0f) / max(eye[k].w, 1e-3f));
    float3 white = sclera.rgb * lerp(float3(1.0f, 1.0f, 1.0f), float3(0.97f, 0.80f, 0.74f), 0.75f * corner * corner);
    float3 vp = i.bind.xyz * 1000.0f + eye_look.z * 13.0f;
    float warp = noise3(vp * 0.55f) * 3.2f;
    float vein = 1.0f - saturate(abs(noise3(float3(vp.x * 0.28f + warp, vp.y * 1.05f + warp, 2.0f)) - 0.5f) * 22.0f);
    vein += 0.6f * (1.0f - saturate(abs(noise3(float3(vp.x * 0.5f - warp, vp.y * 1.9f + warp, 7.0f)) - 0.5f) * 26.0f));
    vein *= saturate((rho / ri - 1.15f) * 1.1f) * sclera.w;
    white *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.86f, 0.36f, 0.30f), saturate(vein * 0.55f));
    // Caruncle: the pink flesh of the inner corner.
    white = lerp(white, float3(0.45f, 0.17f, 0.14f), smoothstep(0.70f, 0.90f, inner));
    float3 albedo = lerp(white, iris_c, limbus);

    // Lids: distance to the margins (m), and how far they stand in front of the eye.
    float s = max(eye[k].w / 0.0124f, 0.3f);
    float to_up = lid_margin(k, true, d.x) - i.bind.y, to_low = i.bind.y - lid_margin(k, false, d.x);
    const float kStand = 0.0016f; // lid margin thickness plus lashes
    float occ_up = 1.0f - 0.80f * exp(-max(to_up, 0.0f) / (0.0030f * s)), occ_low = 1.0f - 0.45f * exp(-max(to_low, 0.0f) / (0.0009f * s));
    float occ_side = 1.0f - 0.6f * smoothstep(0.5f, 1.0f, corner);
#ifdef SKIN_PORTRAIT
    occ_up = 1.0f - 0.72f * exp(-max(to_up, 0.0f) / (0.0021f * s));
    occ_side = 1.0f - 0.4f * smoothstep(0.7f, 1.05f, corner);
#endif
    float lids = lerp(1.0f, occ_up * occ_low * occ_side, eye_look.y);
    // Phase J-3b: the row of lashes over the margin keeps light from the eyeball under it.
    float lash = eye_look.w * exp(-max(to_up, 0.0f) / (0.0028f * s));
    float low_lash = 0.35f * eye_look.w * exp(-max(to_low, 0.0f) / (0.0008f * s));
    lids *= (1.0f - 0.8f * lash) * (1.0f - low_lash);

    float ao = ambient_occlusion(i.position.xy);
    float spin = 6.2831853f * frame_noise(i.position.xy);
    float rough = eye_look.x;
    const float f0 = 0.025f;
    float NdV = max(dot(N, V), 1e-3f);
    float3 diffuse = 0.0f, spec = 0.0f;
    uint count = min(uint(csm_params.z), kMaxSkinLights);
    for (uint l = 0; l < count; ++l) {
        LightSample ls = get_light(l, i.world);
        float flat_ndl = dot(N0, ls.dir);
        if (flat_ndl <= -0.2f) continue;
        float3 lb = mul(transpose(rot), ls.dir);
        // Eyelid shadow: the lid edge projected along the light onto the eye, softer the further it stands off.
        float reach = kStand * s / max(dot(lb, bn), 0.15f);
        float soft = 0.0006f * s;
        float shade = smoothstep(-soft, soft, to_up - reach * max(lb.y, 0.0f)) * smoothstep(-soft, soft, to_low - 0.5f * reach * max(-lb.y, 0.0f));
        float vis = lerp(1.0f, shade, eye_look.y) * (1.0f - 0.7f * lash);
        if (ls.sun) vis *= sun_shadow(i.world, N0, max(flat_ndl, 0.05f), spin);
        if (vis <= 0.0f) continue;
        // The cornea focuses light on the far side of the iris.
        float2 lg = rotate_gaze(lb, -1.0f).xy;
        float caustic = 1.0f + 1.6f * limbus * saturate(-dot(lg, q)) ;
        float wrap = saturate((flat_ndl + 0.2f) / 1.44f); // light spreads inside the sclera
        diffuse += ls.energy * (vis * lerp(wrap, saturate(flat_ndl) * caustic, limbus) / PI);
        float ndl = dot(N, ls.dir);
        if (ndl > 0.0f) spec += ls.energy * (vis * ndl * schlick(max(dot(normalize(V + ls.dir), V), 0.0f), f0) * min(ggx_lobe(N, V, ls.dir, max(rough, 0.05f)), 400.0f));
    }
#ifdef SKIN_PORTRAIT
    // The two strongest lights as softboxes: their rounded window in the mirror direction of the cornea.
    float3 mirror = reflect(-V, N);
    for (uint b = 0; b < min(count, 2u); ++b) {
        LightSample ls = get_light(b, i.world);
        float3 across = normalize(cross(float3(0.0f, 1.0f, 0.0f), ls.dir)), up = cross(ls.dir, across);
        float2 at = float2(dot(mirror, across), dot(mirror, up)) / max(dot(mirror, ls.dir), 0.05f);
        float2 half_size = b == 0u ? float2(0.21f, 0.28f) : float2(0.12f, 0.15f);
        float2 e = abs(at) - half_size + 0.05f;
        float box = smoothstep(0.075f, 0.02f, length(max(e, 0.0f))) * step(0.0f, dot(mirror, ls.dir));
        float open = smoothstep(0.0f, 0.0006f * s, to_up - 0.0004f * s);
        spec += ls.energy * (wet.x * (b == 0u ? 1.6f : 0.55f) * box * open * (0.35f + 0.65f * limbus));
    }
    // Tears: a bead along the lower lid and at the inner corner that mirrors the lights from above.
    float bead = exp(-pow((to_low - 0.00035f * s) / (0.00028f * s), 2.0f)) + 0.6f * smoothstep(0.8f, 0.95f, inner);
    float3 lifted = normalize(N0 + 0.55f * mul(rot, float3(0.0f, 1.0f, 0.0f)));
    for (uint t2 = 0; t2 < count; ++t2) {
        LightSample ls = get_light(t2, i.world);
        spec += ls.energy * (wet.y * bead * 0.9f * pow(saturate(dot(reflect(-V, lifted), ls.dir)), 14.0f));
    }
#endif
    float4 irr = g_irradiance.SampleLevel(g_clamp, N0, 0.0f);
    diffuse += irr.rgb * (lids * min(ao + 0.25f, 1.0f) * camera.w);
    float3 R = reflect(-V, N);
    float3 rb = mul(transpose(rot), R);
    // Reflections of the sky end where the ray would hit a lid.
    float clear_up = lerp(1.0f, smoothstep(0.0f, 0.0012f * s, to_up - kStand * s * max(rb.y, 0.0f) / max(rb.z, 0.15f)), eye_look.y);
    clear_up *= 1.0f - 0.7f * lash;
    clear_up *= 1.0f - 0.85f * eye_look.y * smoothstep(0.1f, 0.65f, rb.x * (k == 0u ? -1.0f : 1.0f)); // the nose hides the sky
    float2 dfg = g_brdf_lut.SampleLevel(g_clamp, float2(NdV, rough), 0.0f);
    spec += g_prefilter.SampleLevel(g_clamp, R, rough * csm_params.w).rgb * irr.a * ((f0 * dfg.x + dfg.y) * clear_up * occ_low * lerp(1.0f, occ_side * occ_side, eye_look.y) * min(ao + 0.25f, 1.0f) * camera.w);

    SkinTargets o;
    o.diffuse = float4(diffuse * albedo, -view_depth(i.world));
    o.specular = float4(spec, 1.0f);
    o.albedo = float4(1.0f, 1.0f, 1.0f, 1.0f);
    return o;
}
