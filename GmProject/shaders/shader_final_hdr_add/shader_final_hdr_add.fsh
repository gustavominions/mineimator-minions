uniform sampler2D uAddTexture;
uniform float uAmount;
uniform int uUsePackedHDR;
uniform float uHDRRange;

varying vec2 vTexCoord;

vec3 decodeHDR(vec4 color)
{
	return color.rgb * color.a * uHDRRange;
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

vec4 writeHDR(vec3 color, float alpha)
{
	if (uUsePackedHDR > 0)
		return encodeHDR(color);
	return vec4(color, alpha);
}

void main()
{
	vec4 baseColor = texture2D(gm_BaseTexture, vTexCoord);
	vec4 addColor = texture2D(uAddTexture, vTexCoord);
	vec3 baseHDR = uUsePackedHDR > 0 ? decodeHDR(baseColor) : baseColor.rgb;
	vec3 addHDR = (uUsePackedHDR > 0 ? decodeHDR(addColor) : addColor.rgb) * uAmount;
	gl_FragColor = writeHDR(baseHDR + addHDR, baseColor.a);
}
