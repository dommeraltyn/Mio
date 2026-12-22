#version 450
#extension GL_ARB_separate_shader_objects : enable

// Mio backdrop effects: bloom bright pass (soft knee) combined with the first downsample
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
	vec3 Color = (Sum / 8.0).rgb;

	float Threshold = gPC.gParams.w;
	float Brightness = max(Color.r, max(Color.g, Color.b));
	float Knee = 0.04;
	float Soft = clamp(Brightness - Threshold + Knee, 0.0, 2.0 * Knee);
	Soft = Soft * Soft / (4.0 * Knee + 0.0001);
	float Contribution = max(Soft, Brightness - Threshold) / max(Brightness, 0.0001);
	FragClr = vec4(Color * Contribution, 1.0);
}
