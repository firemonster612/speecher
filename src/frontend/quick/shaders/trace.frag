#version 440
#extension GL_GOOGLE_include_directive : enable
#include "voicefigure.glsl"
// Trace: a loop of light the voice bends out of round, its last few shapes
// still fading behind it. Then it is a circle, which a bright point winds in.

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

float shapeAt(float a, float turned)
{
    return sin(3.0 * a + turned * 0.85) * 0.21 + cos(2.0 * a - turned * 0.65) * 0.18
         + cos(5.0 * a - turned) * 0.13 + 0.065 * sin(8.0 * a + turned * 0.43);
}

void main()
{
    float t = ending;
    float lock = smoothstep(0.0, 0.68, t);
    float shrink = smoothstep(1.22, 1.43, t);
    float wound = smoothstep(1.06, 1.21, t);
    vec2 p = fromMiddle(pos) / max(0.01, bounce(age) * (1.0 - shrink * 0.99));
    float turned = travel * 5.0 + lock * kTurn;
    float launch = smoothstep(0.0, 0.31, age);
    // The bright point goes round for as long as the work takes.
    float head = travel * 5.8 + smoothstep(0.0, 1.2, t) * kTurn * 1.65 + kTurn * launch + spin * 9.0;
    float drawn = launch * (1.0 - smoothstep(0.64, 1.22, t));
    float power = (1.0 - lock) * sqrt(voiceAt(0.0) * 0.6 + voiceAt(0.074) * 0.4);
    float a = atan(p.y, p.x);
    float behind = fract((head - a) / kTurn);
    float dist = length(p);
    float light = 0.0;
    float shadow = 0.0;
    for (int j = 0; j < 5; ++j) {
        float ago = float(j) * 0.032;
        float h = (1.0 - lock) * sqrt(voiceAt(ago) * 0.58 + voiceAt(ago + 0.074) * 0.42);
        float then = turned - 12.0 * ago;
        float radius = mix(8.0 + 18.0 * h, 13.0 * (1.0 - wound), lock) * (1.0 + shapeAt(a, then) * h);
        float slope = (shapeAt(a + 0.01, then) - shapeAt(a - 0.01, then)) * 50.0 * h;
        float d = (dist - radius) * inversesqrt(1.0 + slope * slope);
        float w = (j == 0 ? 0.97 : 0.27) * mix(1.0, 1.0 - 0.6 * behind, max(power, lock));
        w *= 1.0 - smoothstep(drawn - 0.01, drawn + 0.01, behind);
        light += (bell(d * 1.19) + 0.13 * bell(d * 0.33)) * w;
        shadow += w * bell(d * 0.52);
    }
    float r = mix(8.0 + 18.0 * power, 13.0 * (1.0 - wound), lock) * (1.0 + shapeAt(head, turned) * power);
    float spot = length(p - r * vec2(cos(head), sin(head)));
    float lively = max(max(power, lock), 1.0 - drawn);
    light += (bell(spot * 0.37) * 1.3 + 0.24 * bell(spot * 0.18) + 0.8 * bell((t - 1.21) * 18.0) * bell(spot * 0.157)) * lively;
    // Nothing past the loop's reach.
    float near = smoothstep(65.0, 55.0, dist);
    vec3 lit = (vec3(0.99, 0.995, 1.0) * light + vec3(0.11, 0.18, 0.22) * shadow) * near;
    float cover = 0.94 * min(1.0, shadow * 2.7) + 0.83 * bell(spot * 0.24) * lively;
    fragColor = shine(pos, lit, cover * near) * (1.0 - shrink);
}
