uniform sampler2D uCapture;
uniform sampler2D uDepthBuffer;
uniform sampler2D uBaseEmission;
uniform vec2 uCaptureTexel;
uniform vec2 uScreenSize;
uniform vec4 uTint;
uniform float uRoughness;
uniform float uMix;
uniform float uNear;
uniform float uFar;
uniform float uHDRRange;
uniform int uEmissionMode;
uniform int uUsePackedHDR;

varying vec4 vCapturePosition;
varying vec4 vMainPosition;
varying float vMainDepth;

float unpackDepth(vec4 value)
{
	return dot(value, vec4(1.0, 1.0 / 255.0, 1.0 / 65025.0, 1.0 / 16581375.0));
}

vec3 decodeHDR(vec4 color)
{
	if (uEmissionMode > 0 && uUsePackedHDR > 0)
		return color.rgb * color.a * uHDRRange;
	return color.rgb;
}

vec4 encodeHDR(vec3 color)
{
	color = max(color, vec3(0.0));
	if (uUsePackedHDR <= 0)
		return vec4(color, 1.0);

	float maxColor = max(max(color.r, color.g), color.b);
	if (maxColor <= 0.0)
		return vec4(0.0);
	float multiplier = clamp(ceil((maxColor / uHDRRange) * 255.0) / 255.0, 1.0 / 255.0, 1.0);
	return vec4(clamp(color / (multiplier * uHDRRange), 0.0, 1.0), multiplier);
}

vec3 captureSample(vec2 uv)
{
	return decodeHDR(texture2D(uCapture, uv));
}

void main()
{
	if (vCapturePosition.w <= 0.0 || vMainPosition.w <= 0.0)
		discard;

	vec2 captureUv = (vec2(vCapturePosition.x, -vCapturePosition.y) / vCapturePosition.w + 1.0) * 0.5;
	vec2 mainUv = (vec2(vMainPosition.x, -vMainPosition.y) / vMainPosition.w + 1.0) * 0.5;
	if (captureUv.x <= 0.0 || captureUv.x >= 1.0 || captureUv.y <= 0.0 || captureUv.y >= 1.0)
		discard;
	if (mainUv.x <= 0.0 || mainUv.x >= 1.0 || mainUv.y <= 0.0 || mainUv.y >= 1.0)
		discard;

	float sceneDepth = unpackDepth(texture2D(uDepthBuffer, mainUv));
	// The packed depth is normalized across the camera range. A fixed 0.002
	// allowance represented roughly ten world units at the normal 5000-unit far
	// range, allowing foreground ground to reveal captures below its intersection.
	float depthAllowance = 0.01 / max(uFar - uNear, 1.0);
	if (sceneDepth > 0.0 && sceneDepth + depthAllowance < vMainDepth)
		discard;

	vec2 blur = uCaptureTexel * (uRoughness * uRoughness * 12.0);
	vec3 reflected = captureSample(captureUv) * 0.2;
	reflected += captureSample(captureUv + vec2( blur.x, 0.0)) * 0.1;
	reflected += captureSample(captureUv + vec2(-blur.x, 0.0)) * 0.1;
	reflected += captureSample(captureUv + vec2(0.0,  blur.y)) * 0.1;
	reflected += captureSample(captureUv + vec2(0.0, -blur.y)) * 0.1;
	reflected += captureSample(captureUv + blur) * 0.1;
	reflected += captureSample(captureUv - blur) * 0.1;
	reflected += captureSample(captureUv + vec2( blur.x, -blur.y)) * 0.1;
	reflected += captureSample(captureUv + vec2(-blur.x,  blur.y)) * 0.1;
	reflected *= uTint.rgb;

	float reflectionMix = clamp(uMix, 0.0, 1.0);
	if (uEmissionMode > 0)
	{
		vec3 baseEmission = decodeHDR(texture2D(uBaseEmission, mainUv));
		gl_FragColor = encodeHDR(mix(baseEmission, reflected, reflectionMix));
	}
	else
		gl_FragColor = vec4(reflected, reflectionMix);
}
