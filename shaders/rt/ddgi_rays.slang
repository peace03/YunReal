// Probe ray directions: spherical Fibonacci set, rotated by a per-frame random rotation (the same
// for every probe of a frame, so ddgi_trace and ddgi_update agree).
float3 spherical_fibonacci(float i, float n) {
    const float kPhi = 1.6180339887498948f;
    float phi = 2.0f * PI * frac(i * (kPhi - 1.0f));
    float cos_theta = 1.0f - (2.0f * i + 1.0f) / n;
    float sin_theta = sqrt(saturate(1.0f - cos_theta * cos_theta));
    return float3(cos(phi) * sin_theta, sin(phi) * sin_theta, cos_theta);
}

float3x3 frame_rotation() {
    uint s = pcg_hash(size.z * 9781u + 17u);
    float u1 = rand01(s);
    float u2 = rand01(s);
    float u3 = rand01(s);
    // Uniform random rotation from a unit quaternion (Shoemake 1992).
    float a = sqrt(1.0f - u1);
    float b = sqrt(u1);
    float4 q = float4(a * sin(2.0f * PI * u2), a * cos(2.0f * PI * u2), b * sin(2.0f * PI * u3), b * cos(2.0f * PI * u3));
    float x = q.x, y = q.y, z = q.z, w = q.w;
    return float3x3(1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y - z * w), 2.0f * (x * z + y * w),
                    2.0f * (x * y + z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z - x * w),
                    2.0f * (x * z - y * w), 2.0f * (y * z + x * w), 1.0f - 2.0f * (x * x + y * y));
}

float3 probe_ray_dir(uint ray, uint rays) {
    return normalize(mul(frame_rotation(), spherical_fibonacci(float(ray), float(rays))));
}
