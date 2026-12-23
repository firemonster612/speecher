#version 440
#extension GL_GOOGLE_include_directive : enable
#include "voicefigure.glsl"
// Hot Echo: one glowing line the voice pushes into ridges. Each moment's
// ridge drifts back behind the line and cools: white, ember, then grey.

layout(location = 0) in vec2 pos;
layout(location = 0) out vec4 fragColor;

const int kRidges = 15;
const vec3 kEmber = vec3(1.0, 0.3, 0.07);
const vec3 kHot = vec3(1.0, 0.93, 0.82);

float hash(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float noise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + 1.0), f.x), f.y);
}

// The land the voice raises. A ridge keeps the shape it was spoken with.
float land(float x, float when)
{
    float peaks = noise(vec2(x * 0.125, when * 0.33)) * 0.7 + noise(vec2(x * 0.23 + 9.0, when * 0.6)) * 0.42;
    return pow(peaks, 1.7) * exp(-x * x / 1150.0) * 1.5 + 0.05 * noise(vec2(x * 0.3, when));
}

void main()
{
    vec2 p = fromMiddle(pos);
    float reach = line.y;
    vec3 lit = vec3(0.0);
    float cover = 0.0;
    for (int k = 0; k < kRidges; ++k) {
        // From the back, so nearer ridges hide what is behind them.
        int n = kRidges - 1 - k;
        float back = n == 0 ? 0.0 : float(n) - 1.0 + sub;
        float far = pow(0.93, back);
        float when = first - float(n);
        float x = p.x / far;
        float rise = heldAt(n) * 36.0 * far * smoothstep(bulge.x - 12.0, bulge.x + 12.0, x);
        float base = depth * 46.0 * (1.0 - pow(0.88, back));
        float y = base + rise * land(x, when);
        float slope = (base + rise * land(x + 0.5, when) - y) / 0.5 / far;
        float edge = smoothstep(reach, reach - 16.0, abs(x)) * step(1.0, reach);
        if (n > 0) {
            edge *= smoothstep(0.02, 0.3, depth) * smoothstep(float(kRidges) - 1.0, float(kRidges) - 6.0, back);
        }
        float d = (p.y - y) / sqrt(1.0 + slope * slope);
        float under = smoothstep(0.5, -0.5, d) * step(-1.0, p.y) * edge;
        lit *= 1.0 - under;
        cover = max(cover, under * 0.97);
        vec3 tone = mix(mix(kEmber, kHot, 0.35 + heldAt(n)), kEmber, smoothstep(0.0, 4.0, back));
        tone = mix(tone, vec3(0.4, 0.37, 0.36), smoothstep(4.0, 9.0, back));
        // While the words are worked on, light runs back through the ridges.
        float run = step(0.0, pulse) * bell((back - pulse * 18.0 + 2.0) / 2.2);
        tone = mix(tone, kHot, run * 0.8);
        lit += exp(-d * d * 1.9) * edge * tone * mix(0.3, 1.15, max(far, run));
        lit += kEmber * exp(-abs(p.y - y) / 4.0) * edge * (0.12 + heldAt(n)) * 0.42 * smoothstep(4.0, 0.0, back);
    }
    // A dark hairline under it all, so it shows on a white window.
    float hairline = 0.55 * exp(-abs(p.y + 1.2)) * smoothstep(reach, reach - 10.0, abs(p.x));
    fragColor = shine(pos, lit + glints(p) * kHot, max(cover, hairline));
}
