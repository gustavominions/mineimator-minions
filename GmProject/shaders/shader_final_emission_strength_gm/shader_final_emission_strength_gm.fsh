uniform sampler2D uTexture; // static
uniform sampler2D uTextureMaterial; // static

uniform float uEmissive;
uniform int uMaterialFormat;
uniform float uDefaultEmissive;

uniform float uSampleIndex;
uniform int uAlphaHash;

uniform int uColorsExt;
uniform vec4 uRGBAdd;
uniform vec4 uRGBSub;
uniform vec4 uHSBAdd;
uniform vec4 uHSBSub;
uniform vec4 uHSBMul;
uniform vec4 uMixColor;
uniform int uGlowEnabled;
uniform int uGlowTexture;
uniform vec4 uGlowColor;
uniform int uUsePackedHDR;

varying vec3 vPosition;
varying vec2 vTexCoord;
varying vec4 vColor;
varying vec4 vCustom;
uniform int uMirrorClipEnabled;
uniform vec4 uMirrorClipPlane;

float hash(vec2 c)
{
	return fract(10000.0 * sin(17.0 * c.x + 0.1 * c.y) *
	(0.1 + abs(sin(13.0 * c.y + c.x))));
}

float getEmissive()
{
	vec4 matColor = texture2D(uTextureMaterial, vTexCoord);

	if (uMaterialFormat == 2) // LabPBR
		return (matColor.a < 1.0 ? matColor.a / 0.9961 : 0.0) * uDefaultEmissive;

	if (uMaterialFormat == 1) // SEUS
		return matColor.b * uDefaultEmissive;

	return max(uEmissive, vCustom.z * uDefaultEmissive);
}

vec4 rgbtohsb(vec4 c)
{
	vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
	vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
	vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));

	float d = q.x - min(q.w, q.y);
	float e = 1.0e-10;
	return vec4(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x, c.a);
}

vec4 hsbtorgb(vec4 c)
{
	vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
	vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
	return vec4(c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y), c.a);
}

void main()
{
	if (uMirrorClipEnabled > 0 && dot(vec4(vPosition, 1.0), uMirrorClipPlane) < 0.0)
		discard;

	vec4 baseColor = vColor * texture2D(uTexture, vTexCoord);

	if (baseColor.a == 0.0)
		discard;

	if (uAlphaHash > 0)
	{
		if (baseColor.a < hash(vec2(hash(vPosition.xy + (uSampleIndex / 255.0)), vPosition.z + (uSampleIndex / 255.0))))
			discard;
		else
			baseColor.a = 1.0;
	}

	if (uColorsExt > 0)
	{
		baseColor = clamp(baseColor + uRGBAdd - uRGBSub, 0.0, 1.0);
		baseColor = hsbtorgb(clamp(rgbtohsb(baseColor) + uHSBAdd - uHSBSub, 0.0, 1.0) * uHSBMul);
		baseColor = mix(baseColor, uMixColor, uMixColor.a);
	}

	float glowGate = uGlowEnabled > 0 ? 1.0 : 0.0;
	vec3 glowSource = uGlowTexture > 0 ? baseColor.rgb : vec3(1.0);
	vec3 glowColor = glowSource * uGlowColor.rgb * glowGate;
	float alpha = baseColor.a;

	if (uUsePackedHDR > 0)
		// The packed GM path applies emissive strength in the full-screen
		// threshold pass, where RGBM alpha is not affected by geometry blending.
		gl_FragColor = vec4(glowColor, alpha);
	else
		gl_FragColor = vec4(glowColor * getEmissive() * alpha, alpha);
}
