uniform sampler2D uBaseTexture;
uniform sampler2D uEmissionTexture;
uniform sampler2D uGlowAccumTexture;
uniform sampler2D uMask;
uniform float uGlowStrength;
uniform float uEmissionStrength;
uniform float uHDRRange;
uniform int uUsePackedHDR;
uniform int uBaseTonemapped;
uniform int uTonemapper;
uniform float uExposure;
uniform float uGamma;

varying vec2 vTexCoord;

vec3 decodeHDR(vec4 color)
{
	return color.rgb * color.a * uHDRRange;
}

vec3 RRTAndODTFit(vec3 v)
{
	vec3 a = v * (v + 0.0245786) - 0.000090537;
	vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
	return a / b;
}

vec3 mapACESApprox(vec3 x)
{
	x *= (uExposure / 2.5);
	float a = 2.51;
	float b = 0.03;
	float c = 2.43;
	float d = 0.59;
	float e = 0.14 * (uGamma / 2.2);
	return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 mapFilmic(vec3 x)
{
	float A = 0.22;
	float B = 0.30;
	float C = 0.10;
	float D = 0.20;
	float E = 0.01;
	float F = 0.30;
	return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

vec3 mapACES(vec3 color)
{
	color = vec3(
		color.r * 0.59719 + color.g * 0.35458 + color.b * 0.04823,
		color.r * 0.07600 + color.g * 0.90834 + color.b * 0.01566,
		color.r * 0.02840 + color.g * 0.13383 + color.b * 0.83777
	);
	color = RRTAndODTFit(color);
	color = vec3(
		color.r * 1.60475 + color.g * -0.53108 + color.b * -0.07367,
		color.r * -0.10208 + color.g * 1.10813 + color.b * -0.00605,
		color.r * -0.00327 + color.g * -0.07276 + color.b * 1.07602
	);
	return color;
}

vec3 agxDefaultContrastApprox(vec3 x)
{
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;

    return 15.5 * x4 * x2 - 40.14  * x4 * x + 31.96  * x4 - 6.868  * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

vec3 mulMat3Vec3(
    vec3 r0,
    vec3 r1,
    vec3 r2,
    vec3 v)
{
    return vec3(
        dot(r0, v),
        dot(r1, v),
        dot(r2, v)
    );
}

vec3 mapAGX(vec3 color, float exposure, float gamma)
{
    vec3 AgXInsetMatrixR0 = vec3(0.856627153315983, 0.095121240538159, 0.048251606145858);
    vec3 AgXInsetMatrixR1 = vec3(0.137318972929847, 0.761241990602591, 0.101439036467562);
    vec3 AgXInsetMatrixR2 = vec3(0.111898212999950, 0.076799418603190, 0.811302368396859);
    vec3 AgXOutsetMatrixR0 = vec3(1.127100581814437, -0.110606643096603, -0.016493938717835);
    vec3 AgXOutsetMatrixR1 = vec3(-0.141329763498438, 1.157823702216272, -0.016493938717834);
    vec3 AgXOutsetMatrixR2 = vec3(-0.141329763498438, -0.110606643096603, 1.251936406595041);
    vec3 REC2020_TO_SRGB_R0 = vec3(1.6605, -0.5876, -0.0728);
    vec3 REC2020_TO_SRGB_R1 = vec3(-0.1246, 1.1329, -0.0083);
    vec3 REC2020_TO_SRGB_R2 = vec3(-0.0182, -0.1006, 1.1187);
    vec3 SRGB_TO_REC2020_R0 = vec3(0.6274, 0.3293, 0.0433);
    vec3 SRGB_TO_REC2020_R1 = vec3(0.0691, 0.9195, 0.0113);
    vec3 SRGB_TO_REC2020_R2 = vec3(0.0164, 0.0880, 0.8956);
    float AgxMinEv = -12.47393;
    float AgxMaxEv = 4.026069;

    color *= exposure;
    color = mulMat3Vec3(SRGB_TO_REC2020_R0, SRGB_TO_REC2020_R1, SRGB_TO_REC2020_R2, color);
    color = mulMat3Vec3(AgXInsetMatrixR0, AgXInsetMatrixR1, AgXInsetMatrixR2, color);
    color = max(color, vec3(1e-10));
    color = log2(color);
    color = (color - AgxMinEv) / (AgxMaxEv - AgxMinEv);
    color = clamp(color, 0.0, 1.0);
    color = agxDefaultContrastApprox(color);
    color = mulMat3Vec3(AgXOutsetMatrixR0, AgXOutsetMatrixR1, AgXOutsetMatrixR2, color);
    color = pow(max(vec3(0.0), color), vec3(gamma));
    color = mulMat3Vec3(REC2020_TO_SRGB_R0, REC2020_TO_SRGB_R1, REC2020_TO_SRGB_R2, color);

    return color;
}

vec3 tonemapColor(vec3 color)
{
	if (uTonemapper != 4)
		color *= uExposure;

	if (uTonemapper == 0)
		color = color;
	else if (uTonemapper == 1)
		color /= (1.0 + color);
	else if (uTonemapper == 2)
		color = mapACES(color);
	else if (uTonemapper == 3)
		color = mapFilmic(color);
	else if (uTonemapper == 4)
		color = mapAGX(color, uExposure, uGamma);
	else
		color = mapACESApprox(color);

	if (uTonemapper != 4)
		color = pow(max(color, vec3(0.0)), vec3(1.0 / uGamma));

	return max(color, vec3(0.0));
}

void main()
{
	vec4 baseColor = texture2D(uBaseTexture, vTexCoord);
	vec4 emissionColor = texture2D(uEmissionTexture, vTexCoord);
	vec4 glowColor = texture2D(uGlowAccumTexture, vTexCoord);
	vec3 emission = (uUsePackedHDR > 0 ? decodeHDR(emissionColor) : emissionColor.rgb) * uEmissionStrength;
	vec3 glow = (uUsePackedHDR > 0 ? decodeHDR(glowColor) : glowColor.rgb) * uGlowStrength;

	if (uBaseTonemapped > 1)
	{
		gl_FragColor = vec4(tonemapColor(emission + glow), 0.0);
	}
	else if (uBaseTonemapped > 0)
	{
		vec3 overlay = tonemapColor(emission + glow);
		gl_FragColor = vec4(clamp(baseColor.rgb + overlay, 0.0, 1.0), baseColor.a);
	}
	else
	{
		vec3 hdrColor = baseColor.rgb + emission + glow;
		vec3 color = tonemapColor(hdrColor);
		gl_FragColor = vec4(color, baseColor.a);
	}
}
