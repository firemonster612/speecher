// What the figures of the popup's styles share (VoiceFigure.cpp): the frame,
// FigureFrame member for member after the scene graph's matrix and opacity,
// and how they read and light it. Names must not clash with Metal's.

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 history[16]; // what the voice did lately, newest first
    vec2 line;        // where the line starts and ends, px from the middle
    vec2 bulge;       // a bulge along the line: its place and its size
    vec2 size;        // the item, px
    float middle;     // the figure's middle, px from the item's top
    float px;         // one device pixel, px
    float time;       // seconds since it arrived
    float loud;       // the voice now, 0 to 1
    float glint;      // light at the line's right end, or at both when over 0
    float sealed;     // seconds since the cut healed
    float sub;        // samples since the newest one
    float depth;      // how far apart the ridges are, 0 for one line
    float first;      // the front ridge's number
    float age;        // seconds since it arrived, long ago in reduced motion
    float ending;     // Exposure's and Trace's clock after listening, or -1
    float travel;     // how much has been said, loudness times seconds
    float spin;       // seconds the ending has waited for the work
    float pulse;      // light running through the combed ridges, or -1
    float alpha;
};

const float kTurn = 6.28318531;

float heldAt(int i)
{
    vec4 four = history[i / 4];
    return four[i - 4 * (i / 4)];
}

// Exposure's and Trace's history: the voice that many seconds ago.
float voiceAt(float seconds)
{
    float i = clamp(seconds * 90.0 - sub, 0.0, 62.999);
    return mix(heldAt(int(i)), heldAt(int(i) + 1), fract(i));
}

// How they arrive: past 1 and back.
float bounce(float t) { return 1.0 - exp(-t * 14.0) * (cos(t * 20.0) + 0.42 * sin(t * 20.0)); }

// From the figure's middle, y up, px.
vec2 fromMiddle(vec2 at) { return vec2(at.x - size.x * 0.5, middle - at.y); }

float bell(float x) { return exp(-x * x); }

// 1 up to low, 0 from high on. smoothstep's edges the other way round are
// undefined.
float falling(float low, float high, float x) { return 1.0 - smoothstep(low, high, x); }

// The light at the ends of the line while it is drawn or closes.
float glints(vec2 p)
{
    vec2 a = p - vec2(line.y, 0.0);
    vec2 b = p - vec2(line.x, 0.0);
    return abs(glint) * (exp(-length(a) * 0.75) + 0.7 * exp(-abs(a.y) * 1.8 - abs(a.x) * 0.11))
         + max(glint, 0.0) * (exp(-length(b) * 0.75) + 0.7 * exp(-abs(b.y) * 1.8 - abs(b.x) * 0.11));
}

// Light over what is behind the popup, which cover darkens. It fades out over
// the item's last few pixels, so nothing ends in a straight edge.
vec4 shine(vec2 at, vec3 lit, float cover)
{
    vec2 edge = min(at, size - at);
    float inside = smoothstep(0.0, 14.0, min(edge.x, edge.y));
    lit = clamp(lit, 0.0, 1.0);
    float most = max(lit.r, max(lit.g, lit.b));
    return vec4(lit, most + clamp(cover, 0.0, 1.0) * (1.0 - most)) * inside * alpha * qt_Opacity;
}
