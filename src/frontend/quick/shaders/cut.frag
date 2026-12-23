#version 440
#extension GL_GOOGLE_include_directive : enable
#include "voicefigure.glsl"
// The Cut: the screen as a taut sheet, sliced along the line. The voice pulls
// the cut open from its middle, and it heals shut.

layout(location = 0) in vec2 pos;
layout(location = 0) out vec4 fragColor;

// How far it was pulled, that many samples ago, smooth between them.
float pulledAt(float ago)
{
    float a = clamp(ago - sub + 1.5, 1.0, 22.0);
    int i = int(a + 0.5);
    float t = a - float(i);
    return 0.5 * (0.5 - t) * (0.5 - t) * heldAt(i - 1) + (0.75 - t * t) * heldAt(i)
         + 0.5 * (0.5 + t) * (0.5 + t) * heldAt(i + 1);
}

// How far each edge is from the line at x. The pull starts in the middle and
// runs out to the points.
float openAt(float x)
{
    float u = (x - (line.x + line.y) * 0.5) / max((line.y - line.x) * 0.5, 0.01);
    float k = min(abs(u), 1.0);
    float pull = pulledAt((sqrt(u * u + 0.09) - 0.3) * 7.0);
    float b = (u - bulge.x) / 0.2;
    pull += bulge.y * bell(b) + loud * 0.8 * sin(x * 0.085 - time * 19.0);
    return step(abs(u), 1.0) * (pow(1.0 - k * k, 1.4) * max(pull, 0.0) + 0.5 * smoothstep(1.0, 0.94, k));
}

// Distance to the opening, less than 0 inside it.
float outside(vec2 p)
{
    float past = max(line.x - p.x, p.x - line.y);
    if (past > 0.0) {
        return length(vec2(past, p.y));
    }
    float side = p.y > 0.0 ? 0.9 : 1.1;
    float w = openAt(p.x) * side;
    float slope = openAt(p.x + 1.0) * side - w;
    return (abs(p.y) - w) / sqrt(1.0 + slope * slope);
}

// The sheet, curling away at the edges of the cut.
float sheetAt(vec2 p)
{
    float w = openAt(p.x);
    float d = max(outside(p), 0.0);
    float h = -min(w * 1.2, 20.0) * exp(-d / (3.5 + w * 0.85));
    // The pull shows as a crease past each point.
    float past = max(line.x - p.x, p.x - line.y);
    h -= min(heldAt(2) * 0.16, 2.2) * exp(-sqrt(p.y * p.y + 4.0) / 4.0) * exp(-abs(past) / 16.0);
    // It hums with the voice, and rings once as it seals.
    h += loud * 0.3 * sin(d * 0.26 - time * 26.0) * exp(-d / 26.0) * smoothstep(0.0, 8.0, d);
    h += step(0.0001, sealed) * 3.2 * sin(length(p) * 0.2 - sealed * 26.0) * exp(-length(p) / 30.0) * exp(-sealed * 6.0);
    return h;
}

void main()
{
    vec2 p = fromMiddle(pos);
    vec2 e = vec2(0.6, 0.0);
    float d = outside(p);
    float w = openAt(p.x);
    float soft = 0.6 * px;
    vec3 n = normalize(vec3(sheetAt(p - e.xy) - sheetAt(p + e.xy), sheetAt(p - e.yx) - sheetAt(p + e.yx), 2.0 * e.x));
    vec3 lamp = normalize(vec3(-0.3, 0.78, 0.55));
    float lit = dot(n, lamp) - lamp.z;
    float inside = smoothstep(soft, -soft, d) * step(0.01, line.y - line.x);
    float cover = clamp(max(-lit, 0.0) * 0.95 + 0.3 * exp(-max(d, 0.0) / 3.0) * smoothstep(1.0, 6.0, w), 0.0, 0.92);
    // The sheet's own thickness catches light along the lower edge.
    float lip = bell((d - 0.75) / 0.65) * smoothstep(0.05, 0.5, w);
    float lower = p.y < 0.0 ? 1.0 : 0.0;
    float shade = max(lit, 0.0) * 0.62
                + lip * mix(mix(0.1, 0.5, lower), mix(0.3, 0.95, lower), smoothstep(0.6, 4.0, w));
    fragColor = shine(pos, vec3(shade * (1.0 - inside) + glints(p)), max(cover, inside));
}
