#version 450
layout(location=0) out vec4 color;
layout(push_constant) uniform PC { vec4 c; } pc;
void main(){ color = pc.c; }
