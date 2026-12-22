#version 330 core

// ============================================================================
// MioClient - Liquid Glass Fragment Shader (iOS 26 Style)
// Computes analytical SDF squircle with subpixel AA, volumetric frosted glass,
// directional lens rim-light (top-left bias), and 1-1.5px gradient border.
// ============================================================================

#ifdef GL_ES
precision highp float;
#endif

// Inputs from vertex shader
in vec2 TexCoord;      // UV coordinates [0.0, 1.0] across the quad
in vec4 QuadColor;     // Vertex modulation color

// Uniform parameters
uniform vec2  uSize;         // Element size in pixels: vec2(width, height)
uniform float uRadius;       // Corner radius in pixels
uniform float uSquircleN;    // Superellipse exponent (4.0 = Apple squircle, 2.0 = standard circle)
uniform vec4  uBaseColor;    // Base translucent glass tint (RGBA)
uniform vec4  uAccentColor;  // Theme accent tint for volumetric refraction (RGBA)
uniform vec4  uBorderColor;  // Primary border highlight color (RGBA)
uniform float uBorderWidth;  // Border stroke width in pixels (1.0 - 1.5px)
uniform float uRimIntensity; // Lens rim-light intensity (0.0 - 1.0)
uniform float uGlassVolume;  // Internal volumetric depth factor (0.0 - 1.0)
uniform vec2  uLightDir;     // Normalized light direction vector (default: top-left)

out vec4 FragClr;

// ----------------------------------------------------------------------------
// Signed Distance Field (SDF) of an Apple-style continuous curvature squircle
// ----------------------------------------------------------------------------
float sdSquircle(vec2 p, vec2 halfSize, float r, float n)
{
    vec2 q = abs(p) - (halfSize - vec2(r));
    if (q.x > 0.0 && q.y > 0.0)
    {
        // Continuous G2 superellipse fillet
        return pow(pow(q.x, n) + pow(q.y, n), 1.0 / n) - r;
    }
    // Straight edges and interior
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}

void main()
{
    // 1. Transform UV [0..1] into local pixel coordinates centered at (0, 0)
    vec2 halfSize = uSize * 0.5;
    vec2 p = (TexCoord - vec2(0.5)) * uSize;

    // Radius cannot exceed half the minimum dimension
    float radius = clamp(uRadius, 0.0, min(halfSize.x, halfSize.y));
    float squircleN = max(uSquircleN, 2.0);

    // 2. Evaluate Squircle SDF
    float dist = sdSquircle(p, halfSize, radius, squircleN);

    // 3. Subpixel Anti-Aliasing via screen-space derivatives (fwidth)
    float aa = max(fwidth(dist), 0.75);
    float shapeAlpha = 1.0 - smoothstep(-aa, aa, dist);

    // Early clip for pixels outside the squircle boundary
    if (shapeAlpha <= 0.001)
    {
        discard;
    }

    // Normalized coordinates [-1.0 .. 1.0] from center
    vec2 normCoord = p / halfSize;

    // 4. Volumetric Frosted Glass Base
    // Soft vertical ambient transmission gradient (capturing overhead ambiance)
    float vGradient = 0.5 - 0.5 * normCoord.y;
    
    // Convex optical lens curve (deeper and more luminous in the core)
    float lensCurve = clamp(1.0 - dot(normCoord, normCoord) * 0.35, 0.0, 1.0);

    vec4 glassColor = mix(uBaseColor * 0.90, uBaseColor * 1.18, vGradient);
    glassColor.rgb += uAccentColor.rgb * (0.08 * lensCurve * uGlassVolume);
    glassColor.a = clamp(glassColor.a * (0.86 + 0.18 * lensCurve), 0.0, 1.0);

    // Subtle curved diagonal gloss sweep (iOS 26 signature surface reflection)
    float glossSweep = smoothstep(0.42, -0.28, normCoord.y + normCoord.x * 0.32);
    vec3 glossHighlight = vec3(1.0) * (0.085 * glossSweep * glassColor.a);

    // 5. Volumetric Directional Rim-Light (Top-Left Lens Bevel Highlight)
    // Compute surface normal from SDF gradient
    vec2 q = abs(p) - (halfSize - vec2(radius));
    vec2 cornerDir = max(q, vec2(0.0));
    vec2 surfaceNormal = (length(cornerDir) > 0.001)
        ? normalize(cornerDir * sign(p))
        : normalize(normCoord);

    // Light direction (incoming from top-left: -X, -Y)
    vec2 lightDir = normalize(uLightDir);
    float lightFacing = clamp(dot(-surfaceNormal, lightDir) * 0.5 + 0.5, 0.0, 1.0);

    // Rim-light band inside perimeter (3px - 12px depending on element radius)
    float rimBandWidth = clamp(radius * 0.45, 2.8, 12.0);
    float rimBand = smoothstep(-rimBandWidth, 0.0, dist);

    // Specular Fresnel rim glare (strongest at top and left)
    float rimGlare = pow(lightFacing, 2.2);
    float rimLight = rimBand * (0.30 + 0.90 * rimGlare) * uRimIntensity;
    vec3 rimTint = mix(vec3(1.0), uAccentColor.rgb, 0.28);

    // 6. Ultra-thin 1.0 - 1.5px Gradient Border (Micro-Bevel Edge Separation)
    float borderWidth = clamp(uBorderWidth, 0.8, 2.5);
    float borderInner = dist + borderWidth;
    float borderMask = (1.0 - smoothstep(-aa, aa, borderInner)) - (1.0 - smoothstep(-aa, aa, dist));
    borderMask = clamp(borderMask, 0.0, 1.0);

    // Gradient along perimeter: luminous white/accent at top-left, muted ambient at bottom-right
    vec4 borderGradient = mix(
        uBorderColor * 0.35,
        uBorderColor * 1.30 + vec4(0.20, 0.20, 0.20, 0.12),
        lightFacing
    );

    // 7. Final Color Composite
    vec4 finalColor = glassColor;
    finalColor.rgb += glossHighlight;
    finalColor.rgb += rimTint * rimLight;
    finalColor.a = clamp(finalColor.a + rimLight * 0.40, 0.0, 1.0);

    // Overlay the crisp gradient border
    finalColor = mix(finalColor, borderGradient, borderMask);

    // Modulate by vertex QuadColor (for hover fades and global alpha)
    finalColor *= QuadColor;

    // Apply subpixel anti-aliasing edge factor
    finalColor *= shapeAlpha;

    FragClr = finalColor;
}
