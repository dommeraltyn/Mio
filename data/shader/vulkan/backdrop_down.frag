#version 450
#extension GL_ARB_separate_shader_objects : enable

// Mio backdrop effects: dual kawase downsample
layout(set = 0, binding = 0) uniform sampler2D gTex;

layout(push_constant) uniform SBackdropPassPC
{
	layout(offset = 0) vec4 gParams; // half pixel xy, offset, threshold
} gPC;

layout(location = 0) noperspective in vec2 texCoord;
layout(location = 0) out vec4 FragClr;

void main()
{
	vec2 Uv = texCoord;
	vec2 Hp = gPC.gParams.xy * gPC.gParams.z;
	vec4 Sum = texture(gTex, Uv) * 4.0;
	Sum += texture(gTex, Uv - Hp);
	Sum += texture(gTex, Uv + Hp);
	Sum += texture(gTex, Uv + vec2(Hp.x, -Hp.y));
	Sum += texture(gTex, Uv - vec2(Hp.x, -Hp.y));
	FragClr = vec4((Sum / 8.0).rgb, 1.0);
}
