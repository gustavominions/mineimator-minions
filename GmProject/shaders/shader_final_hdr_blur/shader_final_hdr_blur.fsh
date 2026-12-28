#define MAX_SAMPLES 65

varying vec2 vTexCoord;

uniform vec2 uScreenSize;
uniform float uRadius;
uniform vec2 uDirection;
uniform vec2 uKernel[MAX_SAMPLES];
uniform int uSamples;
uniform int uUsePackedHDR;
uniform float uHDRRange;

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

float mirrorCoord(float value)
{
	value = mod(value, 2.0);
	if (value < 0.0)
		value += 2.0;
	return 1.0 - abs(value - 1.0);
}

vec3 readHDR(vec2 txcoord)
{
	float xcoord = mirrorCoord(txcoord.x);
	float ycoord = mirrorCoord(txcoord.y);

	vec4 color = texture2D(gm_BaseTexture, vec2(xcoord, ycoord));
	if (uUsePackedHDR > 0)
		return decodeHDR(color);
	return color.rgb;
}

vec4 writeHDR(vec3 color)
{
	if (uUsePackedHDR > 0)
		return encodeHDR(color);
	return vec4(color, 1.0);
}

void main()
{
	vec3 blurResult = vec3(0.0);
	float blurWeight = 0.0;
	float directionLength = length(uDirection);
	vec2 blurDirection = directionLength > 0.0 ? uDirection / directionLength : vec2(0.0);
	vec2 blurAmount = (uRadius / uScreenSize) * blurDirection;

	for (int i = 0; i < MAX_SAMPLES; i++)
	{
		if (i >= uSamples)
			break;

		vec2 sampleCoord = vTexCoord + (uKernel[i].y * blurAmount);
		float weight = uKernel[i].x;
		blurResult += weight * readHDR(sampleCoord);
		blurWeight += weight;
	}

	blurResult /= max(blurWeight, 0.0001);
	gl_FragColor = writeHDR(blurResult);
}
