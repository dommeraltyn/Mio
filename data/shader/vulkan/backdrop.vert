#version 450
#extension GL_ARB_separate_shader_objects : enable

// Mio backdrop effects: fullscreen quad generated from gl_VertexIndex (triangle strip, 4 vertices)
layout(location = 0) noperspective out vec2 texCoord;

void main()
{
	vec2 Corner = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));
	texCoord = Corner;
	gl_Position = vec4(Corner * 2.0 - 1.0, 0.0, 1.0);
}
