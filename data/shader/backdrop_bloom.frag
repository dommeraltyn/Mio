// Mio backdrop effects: bloom composite (additive blending is set by the backend)
uniform sampler2D gTex;
uniform float gIntensity;

noperspective in vec2 texCoord;

out vec4 FragClr;

void main()
{
	vec3 Bloom = texture(gTex, texCoord).rgb;
	FragClr = vec4(Bloom * gIntensity, 1.0);
}
