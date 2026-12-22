// Mio backdrop effects: screen aligned quad generated from gl_VertexID (no vertex buffer needed)
uniform vec4 gRect; // x0, y0, x1, y1 in normalized device coordinates

noperspective out vec2 texCoord;

void main()
{
	vec2 Corner = vec2(float(gl_VertexID % 2), float(gl_VertexID / 2));
	vec2 Pos = mix(gRect.xy, gRect.zw, Corner);
	texCoord = Pos * 0.5 + 0.5;
	gl_Position = vec4(Pos, 0.0, 1.0);
}
