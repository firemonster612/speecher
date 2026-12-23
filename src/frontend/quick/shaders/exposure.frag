#version 440
#extension GL_GOOGLE_include_directive : enable
#include "voicefigure.glsl"
// Exposure: each syllable leaves a white-hot core as ribbons of heat, cooling
// from white through orange to violet as they travel. Then the ribbons lock
// into even bars, whose walls close on the core in one last spark.

layout(location = 0) in vec2 pos;
layout(location = 0) out vec4 fragColor;

const float kTurn = 6.28318531;

// The voice that many seconds ago.
float voiceAt(float seconds)
{
    float i = clamp(seconds * 90.0 - sub, 0.0, 62.999);
    return mix(heldAt(int(i)), heldAt(int(i) + 1), fract(i));
}

float bounce(float t) { return 1.0 - exp(-t * 14.0) * (cos(t * 20.0) + 0.42 * sin(t * 20.0)); }

void main()
{
    float t = ending;
    float lock = smoothstep(0.0, 0.4, t);
    float gather = smoothstep(0.49, 1.19, t);
    float fade = smoothstep(1.21, 1.49, t);
    vec2 p = fromMiddle(pos) / (max(0.01, bounce(age)) * (1.0 - 0.94 * fade));
    float x = length(vec2(p.x, 2.0)) - 2.0;
    float y = p.y;
    float now = voiceAt(0.0);
    float ignition = bell((age - 0.13) * 12.0);
    float spark = bell((t - 1.15) * 16.0);
    float reach = 61.0 * (1.0 - gather) * bounce(max(0.0, t * 0.69));
    float flow = travel * 4.8 + 2.2 * lock;
    float heat = 0.0;
    for (int j = 0; j < 5; ++j) {
        float f = float(j) - 2.0;
        // How long ago the sound that has got this far was made.
        float u = length(vec2(p.x, y * 0.69)) + 2.45 * f;
        float then = (voiceAt(u * 0.008) * 2.0 + voiceAt(u * 0.008 - 0.021) + voiceAt(u * 0.008 + 0.021)) * 0.25;
        float h = 2.0 + then * (1.0 - smoothstep(0.0, 80.0, x)) * 18.0;
        float twist = sin(u * 0.096 - flow + p.x * 0.031) + 0.42 * cos(0.22 * u - flow * 2.7 + f * 0.42);
        float off = h * (twist * 0.46 + f * 0.32 + 0.28 * sin(f * 1.4 + flow + 0.073 * p.x)) * (1.0 - lock);
        float d = (y - off) / (h * 0.137 + 0.42);
        heat += (exp(-abs(d) * 1.91) + 0.18 * bell(d * 0.23)) * then * 0.92 * (1.0 - smoothstep(0.0, 82.0, u));
    }
    float bars = pow(max(0.0, cos(x * kTurn / 5.5)), 5.0);
    // As long as the work takes, brightness runs in along the bars.
    float running = 0.82 + 0.5 * smoothstep(0.0, 0.3, spin) * sin(x * 0.16 + spin * 8.0);
    float orderly = (bars * running + 0.12) * (1.0 - smoothstep(reach - 2.0, reach + 1.0, x)) * bell(y * 0.12)
                  + bell((x - reach) * 0.54) * bell(y * 0.065) * 1.6;
    heat = mix(heat, orderly, lock);
    float core = 4.0 + 1.65 * now * (1.0 - lock) + spark * 3.0;
    float r = length(p);
    heat += 1.5 * bell(length(p / vec2(core * 0.82, core))) + 0.27 * bell(r / (core * 2.2));
    heat += (0.45 + 0.4 * now + spark) * exp(-x * 0.095 - abs(y) * 0.78);
    heat += ignition * 0.74 * bell((r - 6.0 * (0.6 + 0.4 * smoothstep(0.04, 0.4, age))) * 0.28);
    // Nothing past the ribbons' reach.
    heat *= smoothstep(94.0, 84.0, x) * smoothstep(47.0, 40.0, abs(y));

    vec3 lit = vec3(1.0, 0.14, 0.016) * smoothstep(0.12, 0.59, heat);
    lit += vec3(0.24, 0.82, 0.16) * smoothstep(0.4, 1.08, heat);
    lit += vec3(0.0, 0.13, 0.8) * smoothstep(0.7, 1.4, heat);
    lit += vec3(0.12, 0.06, 0.63) * bell((heat - 0.175) * 7.0) * smoothstep(0.0, 0.19, heat);
    lit += vec3(0.38, 0.09, 0.07) * bell(length(p / vec2(23.0, 17.0))) * (0.28 + now + spark);
    fragColor = shine(pos, lit, smoothstep(0.0, 0.18, heat) * 0.49) * (1.0 - fade);
}
