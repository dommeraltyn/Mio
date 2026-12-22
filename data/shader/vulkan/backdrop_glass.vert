#version 450
#extension GL_ARB_separate_shader_objects : enable

// Mio backdrop effects: quad around the glass rectangle.
// gRectPx is in window pixels with a bottom-left origin (like OpenGL), it is converted to Vulkan clip space here.
layout(push_constant) uniform SBackdropGlassPC
{
	layout(offset = 0) vec4 gRectPx;
	layout(offset = 112) vec4 gFbSize;
} gPC;

void main()
{
	vec2 Corner = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));
	const float Pad = 2.0;
	vec2 MinPx = gPC.gRectPx.xy - vec2(Pad);
	vec2 MaxPx = gPC.gRectPx.xy + gPC.gRectPx.zw + vec2(Pad);
	vec2 Px = mix(MinPx, MaxPx, Corner);
	vec2 Ndc = vec2(Px.x / gPC.gFbSize.x * 2.0 - 1.0, 1.0 - Px.y / gPC.gFbSize.y * 2.0);
	gl_Position = vec4(Ndc, 0.0, 1.0);
}
