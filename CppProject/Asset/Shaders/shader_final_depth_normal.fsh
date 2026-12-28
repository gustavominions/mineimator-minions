uniform sampler2D uTexture; // static
uniform sampler2D uTextureNormal; // static

uniform float uNormalBufferScale;
uniform float uNormalStrength;
uniform int uMaterialFormat;

uniform float uSampleIndex;
uniform int uAlphaHash;

varying vec3 vPosition;
varying vec2 vTexCoord;
varying float vDepth;
varying vec4 vColor;
varying mat3 vTBN;
uniform int uMirrorClipEnabled;
uniform vec4 uMirrorClipPlane;
uniform int uIsSky;

vec4 packDepth(float f)
{
	return vec4(floor(f * 255.0) / 255.0, fract(f * 255.0), fract(f * 255.0 * (255.0 - ((sin(uSampleIndex * 28.1223)) * 144.173))), 1.0);
}

vec4 packNormal(vec3 n)
{
	return vec4(((n + vec3(1.0)) * 0.5) * uNormalBufferScale, 1.0);
}

uniform int uUseNormalMap; // static
// Tangent-space normal from the normal map, with +Y meaning up the texture
// (OpenGL format). SEUS and LabPBR packs store DirectX-format normals (green
// points down the texture), so their green is flipped. Keep this function the
// same in every shader that samples uTextureNormal: Tests/Test-NormalMapDecode.ps1
// checks the copies.
vec3 sampleNormalMap(vec2 uv)
{
	vec4 texel = texture2D(uTextureNormal, uv);
	if (texel.a < 0.01) // No normal
		return vec3(0.0, 0.0, 1.0);
	
	vec2 xy = texel.xy * 2.0 - 1.0;
	if (uMaterialFormat == 1 || uMaterialFormat == 2) // SEUS, LabPBR
		xy.y = -xy.y;
	
	return vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy))));
}

vec3 getMappedNormal(vec2 uv)
{
	if (uUseNormalMap < 1)
		return vec3(vTBN[2][0], vTBN[2][1], vTBN[2][2]);
	
	vec3 smoothNormal = normalize(mix(vec3(0.0, 0.0, 1.0), sampleNormalMap(uv), uNormalStrength));
	return normalize(vTBN * smoothNormal);
}

float hash(vec2 c)
{
	return fract(10000.0 * sin(17.0 * c.x + 0.1 * c.y) *
	(0.1 + abs(sin(13.0 * c.y + c.x))));
}

void main()
{
	if (uMirrorClipEnabled > 0 && uIsSky < 1 && dot(vec4(vPosition, 1.0), uMirrorClipPlane) < 0.0)
		discard;

	vec2 tex = vTexCoord;
	vec4 baseColor = vColor * texture2D(uTexture, tex);
	
	if (baseColor.a == 0.0)
		discard;
	
	if (uAlphaHash > 0 && (baseColor.a < hash(vec2(hash(vPosition.xy + (uSampleIndex / 255.0)), vPosition.z + (uSampleIndex / 255.0)))))
		discard;
	
	// Depth
	gl_FragData[0] = packDepth(vDepth);
	
	// Normal
	gl_FragData[1] = packNormal(getMappedNormal(tex));
}
