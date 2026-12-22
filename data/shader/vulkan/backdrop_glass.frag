#version 450
#extension GL_ARB_separate_shader_objects : enable

// Mio backdrop effects: liquid glass (Vulkan version of data/shader/backdrop_glass.frag)
// Rounded rectangle that refracts the captured backdrop, with optional chromatic aberration,
// rim light, border and animated rain droplets. All math is done in window pixels with a
// bottom-left origin, like the OpenGL version, gl_FragCoord is flipped below.
layout(set = 0, binding = 0) uniform sampler2D gSharp; // full resolution copy of the backdrop
layout(set = 0, binding = 1) uniform sampler2D gBlur; // blurred backdrop

layout(push_constant) uniform SBackdropGlassPC
{
	layout(offset = 0) vec4 gRectPx; // x, y (bottom-left origin), w, h
	layout(offset = 16) vec4 gRadius; // top right, bottom right, top left, bottom left
	layout(offset = 32) vec4 gTint; // rgb, a = strength
	layout(offset = 48) vec4 gParams0; // opacity, blur mix, saturation, brightness
	layout(offset = 64) vec4 gParams1; // refraction, chromatic, rim light, droplets
	layout(offset = 80) vec4 gParams2; // time, border width (px), pixel scale, unused
	layout(offset = 96) vec4 gBorderColor;
	layout(offset = 112) vec4 gFbSize; // framebuffer width, height, unused, unused
} gPC;

layout(location = 0) out vec4 FragClr;

float SdRoundBox(vec2 P, vec2 HalfSize, vec4 R)
{
	R.xy = (P.x > 0.0) ? R.xy : R.zw;
	R.x = (P.y > 0.0) ? R.x : R.y;
	vec2 Q = abs(P) - HalfSize + R.x;
	return min(max(Q.x, Q.y), 0.0) + length(max(Q, 0.0)) - R.x;
}

float Hash12(vec2 P)
{
	vec3 P3 = fract(vec3(P.xyx) * 0.1031);
	P3 += dot(P3, P3.yzx + 33.33);
	return fract((P3.x + P3.y) * P3.z);
}

vec2 Hash22(vec2 P)
{
	vec3 P3 = fract(vec3(P.xyx) * vec3(0.1031, 0.1030, 0.0973));
	P3 += dot(P3, P3.yzx + 33.33);
	return fract((P3.xx + P3.yz) * P3.zy);
}

vec3 SampleScene(vec2 PixelPos, float BlurMix)
{
	vec2 Uv = clamp(PixelPos / gPC.gFbSize.xy, vec2(0.0), vec2(1.0));
	Uv.y = 1.0 - Uv.y; // the captured image is stored top-down in Vulkan
	if(BlurMix <= 0.001)
		return texture(gSharp, Uv).rgb;
	if(BlurMix >= 0.999)
		return texture(gBlur, Uv).rgb;
	vec3 Sharp = texture(gSharp, Uv).rgb;
	vec3 Blurred = texture(gBlur, Uv).rgb;
	return mix(Sharp, Blurred, BlurMix);
}

// static droplets on a jittered grid, they slowly appear and evaporate
// returns xy = lens normal (scaled by mask), z = mask
vec3 StaticDrops(vec2 P, float CellSize, float Time)
{
	vec2 G = P / CellSize;
	vec2 Id = floor(G);
	vec2 F = fract(G) - 0.5;
	vec2 H = Hash22(Id);
	float Present = step(0.42, Hash12(Id + 17.13));
	float Life = fract(Time * (0.03 + H.x * 0.04) + H.y);
	float Fade = smoothstep(0.0, 0.08, Life) * (1.0 - smoothstep(0.75, 1.0, Life));
	// Keep each complete bead inside its cell to avoid clipped grid seams.
	vec2 Center = (H - 0.5) * 0.48;
	float Radius = mix(0.09, 0.25, Hash12(Id + 3.7)) * (0.6 + 0.4 * Fade);
	vec2 D = F - Center;
	float Dist = length(D);
	float AA = max(fwidth(Dist), 0.001);
	float Mask = (1.0 - smoothstep(Radius - AA, Radius + AA, Dist)) * Present * Fade;
	vec2 R = D / max(Radius, 0.0001);
	// Spherical-cap normal: curvature persists up to the bead silhouette.
	return vec3(R * inversesqrt(max(1.0 - dot(R, R) * 0.8, 0.2)) * 0.65 * Mask, Mask);
}

// droplets sliding down the glass, leaving a thin trail
vec3 SlidingDrops(vec2 P, float CellSize, float Time)
{
	vec2 G = P / vec2(CellSize, CellSize * 2.5);
	float Column = floor(G.x);
	float ColumnHash = Hash12(vec2(Column, 4.21));
	float Speed = 0.10 + ColumnHash * 0.18;
	G.y += Time * Speed + ColumnHash * 7.0;
	vec2 Id = vec2(Column, floor(G.y));
	vec2 F = fract(G) - 0.5;
	float Present = step(0.62, Hash12(Id + 9.31));
	float Wobble = sin(Id.y * 6.2831 + ColumnHash * 6.2831) * 0.08;
	vec2 Center = vec2((Hash12(Id) - 0.5) * 0.4 + Wobble, -0.25);
	vec2 D = (F - Center) * vec2(1.0, 2.5);
	float Radius = 0.2;
	float Dist = length(D);
	float AA = max(fwidth(Dist), 0.001);
	float Drop = 1.0 - smoothstep(Radius - AA, Radius + AA, Dist);
	// trail above the drop (y is up in window space)
	float TrailX = (1.0 - smoothstep(0.0, 0.07, abs(F.x - Center.x)));
	float TrailY = smoothstep(Center.y, 0.5, F.y) * (1.0 - smoothstep(0.35, 0.5, F.y));
	float Trail = TrailX * TrailY * 0.18;
	float Mask = max(Drop, Trail) * Present;
	return vec3(D / Radius * 0.85 * Drop * Present, Mask);
}

void main()
{
	vec2 Frag = vec2(gl_FragCoord.x, gPC.gFbSize.y - gl_FragCoord.y);
	vec2 HalfSize = gPC.gRectPx.zw * 0.5;
	vec2 Center = gPC.gRectPx.xy + HalfSize;
	vec2 P = Frag - Center;


 // World effects share the glass pipeline and preserve the 128-byte Vulkan ABI.
 if(gPC.gParams2.w > 1.5)
 {
  vec2 Local = (Frag - gPC.gRectPx.xy) / max(gPC.gRectPx.zw, vec2(1.0));
  if(any(lessThan(Local, vec2(0))) || any(greaterThan(Local, vec2(1)))) discard;
  vec2 World = gPC.gRadius.xy + vec2(Local.x, 1.0 - Local.y) * gPC.gRadius.zw;
  float Band = 1.0 - smoothstep(0.0, max(gPC.gBorderColor.w, 1.0), abs(length(World - gPC.gBorderColor.xy) - gPC.gBorderColor.z));
  vec2 GridDistance = abs(fract(World / 16.0 + 0.5) - 0.5) * 16.0;
  float Grid = 1.0 - smoothstep(0.3, 1.2, min(GridDistance.x, GridDistance.y));
  FragClr = vec4(gPC.gTint.rgb * (0.65 + 0.35 * Grid), Band * (0.13 + 0.65 * Grid) * gPC.gParams0.x);
  return;
 }
 if(gPC.gParams2.w > 0.5)
 {
  vec2 Q = P / max(HalfSize, vec2(1.0));
  float R = length(Q);
  float Mask = 1.0 - smoothstep(0.97, 1.0, R);
  if(Mask <= 0.0) discard;
  float Angle = atan(Q.y, Q.x);
  float Time = gPC.gParams2.x;
  float Swirl = sin(Angle * 3.0 + R * 12.0 - Time * 3.0);
  float Fine = sin(Angle * 7.0 - R * 17.0 + Time * 4.5);
  vec2 N = Q / max(R, .001), Tangent = vec2(-N.y, N.x);
  float Fresnel = pow(clamp(R, 0.0, 1.0), 4.0);
  float Envelope = (1.0 - smoothstep(.88, 1.0, R));
  float Twist = (1.0 - R) * .75 + sin(R * 9.0 - Time * 2.8) * .20;
  vec2 Bent = Q * (1.0 + .18 * sin(R * 8.0 - Time * 2.5));
  float Cosa = cos(Twist), Sina = sin(Twist);
  Bent = vec2(Cosa * Bent.x - Sina * Bent.y, Sina * Bent.x + Cosa * Bent.y);
  vec2 Offset = ((Bent - Q) * HalfSize + N * sin(R * 21.0 - Time * 5.0) * 5.0 * gPC.gParams2.z + Tangent * Swirl * HalfSize * .09) * gPC.gParams1.x * Envelope;
  vec2 Split = N * gPC.gParams1.y * gPC.gParams2.z * (1.5 + Fresnel * 4.0);
  vec3 C = vec3(SampleScene(Frag + Offset + Split, 0.0).r, SampleScene(Frag + Offset, 0.0).g, SampleScene(Frag + Offset - Split, 0.0).b);
  float Lip = exp(-pow((R - .89) * 24.0, 2.0));
  float Vortex = pow(max(0.0, Swirl), 8.0) * (.25 + .75 * R) + pow(max(0.0, Fine), 14.0) * .16;
  C = mix(C, gPC.gTint.rgb * .28, .23 * (1.0 - Fresnel));
  C += gPC.gTint.rgb * (Lip * (1.3 + .4 * Swirl) + Fresnel * .3 + Vortex * .4);
  C += vec3(.6, .75, 1.0) * Lip * .35;
  FragClr = vec4(C, Mask * gPC.gParams0.x);
  return;
 }

	float Dist = SdRoundBox(P, HalfSize, gPC.gRadius);
	float Mask = clamp(0.5 - Dist, 0.0, 1.0);
	if(Mask <= 0.0)
		discard;

	float Opacity = gPC.gParams0.x;
	float BlurMix = gPC.gParams0.y;
	float Saturation = gPC.gParams0.z;
	float Brightness = gPC.gParams0.w;
	float Refraction = gPC.gParams1.x;
	float Chromatic = gPC.gParams1.y;
	float RimLight = gPC.gParams1.z;
	float Droplets = gPC.gParams1.w;
	float Time = gPC.gParams2.x;
	float BorderWidth = gPC.gParams2.y;
	float PixelScale = gPC.gParams2.z;

	// edge factor: 1 at the border, 0 deep inside
	float MinHalf = min(HalfSize.x, HalfSize.y);
	float EdgeWidth = max(min(MinHalf * 0.45, 22.0 * PixelScale), 1.0);
	// The whole captured scene (map, players and HUD) is magnified through the
	// lens; the bevel adds stronger bending near its silhouette.
	vec2 BodyOffset = -P * (Refraction * 0.06);
	// Glass interiors need one backdrop sample, with no bevel or RGB split.
	// Keep the full path for droplets and any border reaching this far inward.
	if(Droplets <= 0.0 && -Dist > max(EdgeWidth, max(BorderWidth + 1.0, 3.0 * PixelScale)))
	{
		vec3 Color = SampleScene(Frag + BodyOffset, BlurMix);
		float Luma = dot(Color, vec3(0.2126, 0.7152, 0.0722));
		Color = mix(vec3(Luma), Color, Saturation) * Brightness;
		Color = mix(Color, gPC.gTint.rgb, clamp(gPC.gTint.a, 0.0, 1.0));
		FragClr = vec4(Color, Mask * Opacity);
		return;
	}
	float Edge = 1.0 - clamp(-Dist / EdgeWidth, 0.0, 1.0);
	float Edge2 = Edge * Edge;
	float Edge3 = Edge2 * Edge;
	BlurMix *= 1.0 - Edge2 * 0.35;

	// Analytic rounded-box normal avoids finite-difference seams along long
	// sides. The spherical bevel steepens continuously towards every edge.
	vec4 Radii = gPC.gRadius;
	Radii.xy = P.x > 0.0 ? Radii.xy : Radii.zw;
	float Radius = P.y > 0.0 ? Radii.x : Radii.y;
	vec2 Q = abs(P) - HalfSize + Radius;
	vec2 Outside = max(Q, vec2(0.0));
	vec2 Normal = length(Outside) > 0.0001 ? normalize(Outside) * sign(P) :
		(Q.x > Q.y ? vec2(sign(P.x), 0.0) : vec2(0.0, sign(P.y)));
	float Slope = Edge * inversesqrt(max(1.0 - Edge * Edge * 0.92, 0.08));
	vec2 Offset = BodyOffset - Normal * Slope * Refraction * EdgeWidth * 0.55;

	// rain droplets act like tiny lenses and show a sharper image
	float DropMask = 0.0;
	vec2 DropNormal = vec2(0.0);
	if(Droplets > 0.0)
	{
		vec2 Local = Frag - gPC.gRectPx.xy;
		float Cell = clamp(min(gPC.gRectPx.z, gPC.gRectPx.w) * 0.75, 12.0 * PixelScale, 30.0 * PixelScale);
		vec3 A = StaticDrops(Local, Cell, Time);
		vec3 B = StaticDrops(Local + vec2(31.7, 11.3) * PixelScale, Cell * 1.7, Time * 0.8 + 3.0);
		vec3 C = SlidingDrops(Local, Cell * 1.4, Time);
		// Keep overlapping beads from adding into an oversized lens.
		DropNormal = A.z > B.z * 0.9 ? A.xy : B.xy;
		DropNormal = C.z > max(A.z, B.z * 0.9) ? C.xy : DropNormal;
		DropMask = clamp(max(A.z, max(B.z * 0.9, C.z)), 0.0, 1.0) * Droplets;
		DropNormal *= Droplets;
		// a drop works like a tiny fisheye lens: it shows a flipped, magnified view of its surroundings
		Offset -= DropNormal * Cell * 0.85;
		BlurMix = mix(BlurMix, 0.0, DropMask);
	}

	// chromatic aberration along the normal
	float Aberration = Chromatic * (Edge2 * 3.5 + DropMask * 1.5) * PixelScale;
	vec2 AberrationDir = Normal + DropNormal * 0.5;
	vec3 Color;
	if(Aberration < 0.001)
		Color = SampleScene(Frag + Offset, BlurMix);
	else
	{
		Color.r = SampleScene(Frag + Offset + AberrationDir * Aberration, BlurMix).r;
		Color.g = SampleScene(Frag + Offset, BlurMix).g;
		Color.b = SampleScene(Frag + Offset - AberrationDir * Aberration, BlurMix).b;
	}

	// saturation / brightness / tint
	float Luma = dot(Color, vec3(0.2126, 0.7152, 0.0722));
	Color = mix(vec3(Luma), Color, Saturation) * Brightness;
	Color = mix(Color, gPC.gTint.rgb, clamp(gPC.gTint.a, 0.0, 1.0));
	// Glass bead highlights remain visible against uniform backgrounds too.
	float DropLight = max(0.0, dot(normalize(vec2(-.45, .9)), DropNormal));
	Color += vec3(.72, .84, 1.0) * DropLight * .42;
	Color *= 1.0 - DropMask * .12;

	// Continuous glass rim on all four panel edges; top-left light adds direction.
	vec2 LightDir = normalize(vec2(-0.55, 0.85));
	float Facing = dot(Normal, LightDir);
	float Rim = pow(Edge, 5.0) * (0.60 + 0.40 * max(Facing, 0.0)) * RimLight;
	float InnerLine = (1.0 - smoothstep(0.0, 1.6 * PixelScale, abs(-Dist - 1.2 * PixelScale))) * 0.35 * RimLight;
	Color += vec3(Rim * 0.55 + InnerLine * (0.75 + 0.25 * Facing));
	Color *= 1.0 - Edge3 * 0.18 * RimLight * max(-Facing, 0.0);

	// droplet shading: pseudo 3D normal, specular dot on the top left, darker bottom rim
	if(DropMask > 0.0)
	{
		vec2 Dn = DropNormal / max(Droplets, 0.0001);
		float DropLen = clamp(length(Dn), 0.0, 1.0);
		vec3 N3 = normalize(vec3(Dn, sqrt(max(1.0 - DropLen * DropLen, 0.04))));
		float Spec = pow(max(dot(N3, normalize(vec3(-0.45, 0.6, 0.65))), 0.0), 28.0);
		float RimDark = smoothstep(0.55, 1.0, DropLen) * (0.45 + 0.55 * max(-Dn.y, 0.0));
		Color = mix(Color, Color * 1.07 + vec3(0.025), DropMask);
		Color *= 1.0 - RimDark * 0.38 * DropMask;
		Color += vec3(0.88, 0.95, 1.0) * Spec * 1.3 * DropMask;
		float Caustic = pow(max(0.0, dot(Dn, normalize(vec2(.45, -.8)))), 6.0);
		Color += vec3(.65, .8, 1.0) * Caustic * .24 * DropMask;
	}

	// border
	if(BorderWidth > 0.0 && gPC.gBorderColor.a > 0.0)
	{
		float BorderMask = clamp(BorderWidth - (-Dist) + 0.5, 0.0, 1.0);
		Color = mix(Color, gPC.gBorderColor.rgb, BorderMask * gPC.gBorderColor.a);
	}

	FragClr = vec4(Color, Mask * Opacity);
}
