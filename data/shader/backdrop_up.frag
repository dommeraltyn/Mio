// Mio backdrop effects: dual kawase upsample
uniform sampler2D gTex;
uniform vec2 gHalfPixel;
uniform float gOffset;

noperspective in vec2 texCoord;

out vec4 FragClr;

void main()
{
	vec2 Uv = texCoord;
	vec2 Hp = gHalfPixel * gOffset;
	vec4 Sum = texture(gTex, Uv + vec2(-Hp.x * 2.0, 0.0));
	Sum += texture(gTex, Uv + vec2(-Hp.x, Hp.y)) * 2.0;
	Sum += texture(gTex, Uv + vec2(0.0, Hp.y * 2.0));
	Sum += texture(gTex, Uv + vec2(Hp.x, Hp.y)) * 2.0;
	Sum += texture(gTex, Uv + vec2(Hp.x * 2.0, 0.0));
	Sum += texture(gTex, Uv + vec2(Hp.x, -Hp.y)) * 2.0;
	Sum += texture(gTex, Uv + vec2(0.0, -Hp.y * 2.0));
	Sum += texture(gTex, Uv + vec2(-Hp.x, -Hp.y)) * 2.0;
	FragClr = vec4((Sum / 12.0).rgb, 1.0);
}
