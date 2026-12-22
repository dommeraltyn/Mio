#version 450
#extension GL_ARB_separate_shader_objects : enable

// Mio backdrop effects: bloom composite (additive blending is set by the pipeline)
layout(set = 0, binding = 0) uniform sampler2D gTex;

layout(push_constant) uniform SBackdropPassPC
{
	layout(offset = 0) vec4 gParams; // x = intensity
} gPC;

layout(location = 0) noperspective in vec2 texCoord;
layout(location = 0) out vec4 FragClr;

void main()
{
	vec3 Bloom = texture(gTex, texCoord).rgb;
	FragClr = vec4(Bloom * gPC.gParams.x, 1.0);
}
