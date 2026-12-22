// Mio backdrop effects: bloom bright pass (soft knee) combined with the first downsample
uniform sampler2D gTex;
uniform vec2 gHalfPixel;
uniform float gOffset;
uniform float gThreshold;

noperspective in vec2 texCoord;

out vec4 FragClr;

void main()
{
	vec2 Uv = texCoord;
	vec2 Hp = gHalfPixel * gOffset;
	vec4 Sum = texture(gTex, Uv) * 4.0;
	Sum += texture(gTex, Uv - Hp);
	Sum += texture(gTex, Uv + Hp);
	Sum += texture(gTex, Uv + vec2(Hp.x, -Hp.y));
	Sum += texture(gTex, Uv - vec2(Hp.x, -Hp.y));
	vec3 Color = (Sum / 8.0).rgb;

	float Brightness = max(Color.r, max(Color.g, Color.b));
	float Knee = 0.04;
	float Soft = clamp(Brightness - gThreshold + Knee, 0.0, 2.0 * Knee);
	Soft = Soft * Soft / (4.0 * Knee + 0.0001);
	float Contribution = max(Soft, Brightness - gThreshold) / max(Brightness, 0.0001);
	FragClr = vec4(Color * Contribution, 1.0);
}
