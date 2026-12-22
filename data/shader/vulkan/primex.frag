#version 450
#extension GL_ARB_separate_shader_objects : enable

#ifdef TW_TEXTURED
layout(binding = 0) uniform sampler2D gTextureSampler;
#endif

layout(push_constant) uniform SVertexColorBO {
	layout(offset = 48) vec4 gVerticesColor;
	layout(offset = 64) vec4 gGlint;
} gColorBO;

layout (location = 0) noperspective in vec2 texCoord;
layout (location = 1) noperspective in vec4 vertColor;

layout (location = 0) out vec4 FragClr;
void main()
{
#ifdef TW_TEXTURED
	vec4 tex = texture(gTextureSampler, texCoord);
	FragClr = tex * vertColor * gColorBO.gVerticesColor;
#else
	FragClr = vertColor * gColorBO.gVerticesColor;
#endif

#ifdef TW_TEXTURED
 // Negative-time material modes: flat mask, outline, glow and texture-preserving fill.
 vec4 Material = gColorBO.gGlint;
 if(Material.x <= -5.0 && Material.x > -10.0)
 {
  FragClr.rgb = mix(FragClr.rgb, Material.yzw, clamp(-Material.x - 5.0, 0.0, 1.0));
  return;
 }
 if(Material.x <= -2.0)
 {
  float Coverage = tex.a;
  if(Material.x <= -3.0)
  {
   // Screen-space offsets follow rotated/scaled sprite UVs and the skin's alpha,
   // rather than approximating the body and feet with geometric shapes.
   vec2 Dx = dFdx(texCoord);
   vec2 Dy = dFdy(texCoord);
   bool CustomOutline = Material.x <= -10.0;
   bool Glow = !CustomOutline && Material.x <= -4.0;
   float Radius = CustomOutline ? clamp(-Material.x - 10.0, 0.25, 8.0) : (Glow ? 3.5 : 1.25);
   Coverage = 0.0;
   for(int i = 0; i < 16; ++i)
   {
    float Angle = float(i) * 0.3926990817;
    vec2 Offset = (cos(Angle) * Dx + sin(Angle) * Dy) * Radius;
    float A = texture(gTextureSampler, texCoord + Offset).a;
    if(Glow)
     Coverage += A / 16.0;
    else
     Coverage = max(Coverage, A);
   }
  }
  FragClr = vec4(Material.yzw, Coverage * (vertColor.a * gColorBO.gVerticesColor.a));
  return;
 }
 if(gColorBO.gGlint.x >= 0.0)
 {
	 vec4 Glint = gColorBO.gGlint;
	 vec3 Tint = abs(Glint.yzw);
	 float T = Glint.x;
	 vec2 UV = texCoord * 18.0;
	 float Ribbon = .5 + .5 * sin(UV.x + UV.y * .65 - T * 1.8);
	 float Counter = .5 + .5 * sin(UV.x * .55 - UV.y + T * 1.2);
	 float Band = pow(Ribbon, 6.0);
	 if(Glint.y < 0.0)
	 {
		 Band = smoothstep(.42, .95, Ribbon) * .72 + pow(Counter, 8.0) * .28;
		 // A separate material pass keeps the enchantment visible on dark skins.
		 FragClr.rgb = Tint * (.55 + Band * .65) + vec3(pow(Band, 5.0) * .28);
		 FragClr.a *= Glint.z < 0.0 ? .52 + Band * .48 : Band * .9;
	 }
	 else
	 {
		 FragClr.rgb = Tint + vec3(Band * .3);
		 FragClr.a *= Band * .85;
	 }

 }
#endif
}
