uniform float uThreshold;
uniform int uEmissionMode;
uniform int uUsePackedHDR;
uniform float uHDRRange;
uniform float uExposure;
uniform int uUseAlphaMask;
uniform sampler2D uDiffuseTexture;
uniform sampler2D uEmissiveTexture;
uniform sampler2D uPackedEmissiveTexture;
uniform sampler2D uAlphaMask;
uniform sampler2D uVolumeEmissiveTexture;
uniform int uVolumeEmissionEnabled;

varying vec2 vTexCoord;

float unpackEmissive(vec4 c)
{
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

vec4 encodeHDR(vec3 color)
{
	color = max(color, vec3(0.0));
	float maxColor = max(max(color.r, color.g), color.b);
	if (maxColor <= 0.0)
		return vec4(0.0);
	float multiplier = clamp(ceil((maxColor / uHDRRange) * 255.0) / 255.0, 1.0 / 255.0, 1.0);
	return vec4(clamp(color / (multiplier * uHDRRange), 0.0, 1.0), multiplier);
}

vec4 writeHDR(vec3 color)
{
	if (uUsePackedHDR > 0)
		return encodeHDR(color);
	return vec4(color, 1.0);
}

void main()
{
	vec4 baseColor = texture2D(gm_BaseTexture, vTexCoord);

	if (uEmissionMode == 1)
	{
		vec4 glowSource = texture2D(uEmissiveTexture, vTexCoord);
		float packedEmissionStrength = unpackEmissive(texture2D(uPackedEmissiveTexture, vTexCoord) * 255.0);
		vec3 emissionColor;

		if (uUsePackedHDR > 0)
			emissionColor = glowSource.rgb * packedEmissionStrength * glowSource.a;
		else
			emissionColor = glowSource.rgb;

		// Volumes skip the G-buffer, and packed HDR cannot be hardware blended
		if (uVolumeEmissionEnabled > 0)
			emissionColor += texture2D(uVolumeEmissiveTexture, vTexCoord).rgb;

		gl_FragColor = writeHDR(emissionColor);
	}
	else if (uEmissionMode == 2)
	{
		vec4 diffuseColor = texture2D(uDiffuseTexture, vTexCoord);
		float packedEmissionStrength = unpackEmissive(texture2D(uPackedEmissiveTexture, vTexCoord) * 255.0);
		gl_FragColor = writeHDR(diffuseColor.rgb * packedEmissionStrength);
	}
	else
	{
		float brightness = dot(baseColor.rgb * uExposure, vec3(0.2126, 0.7152, 0.0722));
		float softness = 0.1;
		float mask = smoothstep(uThreshold - softness, uThreshold + softness, brightness);
		if (uUseAlphaMask > 0)
			mask *= texture2D(uAlphaMask, vTexCoord).a;
		gl_FragColor = writeHDR(baseColor.rgb * mask);
	}
}
