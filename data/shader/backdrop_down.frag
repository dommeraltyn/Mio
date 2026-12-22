// Mio backdrop effects: dual kawase downsample
uniform sampler2D gTex;
uniform vec2 gHalfPixel;
uniform float gOffset;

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
	FragClr = vec4((Sum / 8.0).rgb, 1.0);
}
