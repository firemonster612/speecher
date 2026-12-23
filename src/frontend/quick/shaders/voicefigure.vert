#version 440
#extension GL_GOOGLE_include_directive : enable
#include "voicefigure.glsl"

// A figure's quad (ShaderQuad.cpp). Its second attribute is the item's own
// pixels: the batch renderer may move vertex into the scene.
layout(location = 0) in vec4 vertex;
layout(location = 1) in vec2 itemPos;
layout(location = 0) out vec2 pos;

void main()
{
    pos = itemPos;
    gl_Position = qt_Matrix * vertex;
}
