/// shader_preview_gobo

uniform sampler2D uTexture;
uniform sampler2D uGoboTexture;
uniform mat4 uLightMatrix;
uniform vec2 uGoboScale;
uniform vec2 uGoboOffset;
uniform float uGoboRotation;
uniform float uGoboIntensity;
uniform float uGoboBlur;
uniform float uGoboEdgeFeather;
uniform bool uGoboTiling;
uniform bool uGoboInvert;
uniform vec4 uPreviewColor;

varying vec3 vPosition;
varying vec2 vTexCoord;
varying vec4 vColor;

vec3 goboSample(vec2 uv)
{
	if (!uGoboTiling && (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0))
		return vec3(1.0);
	vec3 gobo = texture2D(uGoboTexture, uv).rgb;
	return uGoboInvert ? vec3(1.0) - gobo : gobo;
}

float goboTransmission(vec2 projectionUV)
{
	vec2 uv = projectionUV - vec2(0.5);
	float s = sin(uGoboRotation);
	float c = cos(uGoboRotation);
	uv = vec2(c * uv.x - s * uv.y, s * uv.x + c * uv.y);
	uv = uv * max(uGoboScale, vec2(0.0001)) + uGoboOffset + vec2(0.5);

	vec3 gobo = goboSample(uv);
	if (uGoboBlur > 0.0001)
	{
		vec2 blur = vec2(uGoboBlur);
		gobo = gobo * 0.4 +
			goboSample(uv + vec2( blur.x, 0.0)) * 0.15 +
			goboSample(uv + vec2(-blur.x, 0.0)) * 0.15 +
			goboSample(uv + vec2(0.0,  blur.y)) * 0.15 +
			goboSample(uv + vec2(0.0, -blur.y)) * 0.15;
	}

	float transmission = mix(1.0, dot(gobo, vec3(0.2126, 0.7152, 0.0722)), clamp(uGoboIntensity, 0.0, 1.0));
	if (uGoboEdgeFeather > 0.0001)
	{
		float coneEdge = length(projectionUV - vec2(0.5)) * 2.0;
		transmission = mix(1.0, transmission, 1.0 - smoothstep(1.0 - uGoboEdgeFeather, 1.0, coneEdge));
	}
	return transmission;
}

void main()
{
	if (texture2D(uTexture, vTexCoord).a * vColor.a < 0.01)
		discard;

	vec4 projected = uLightMatrix * vec4(vPosition, 1.0);
	if (projected.w <= 0.0)
		discard;

	vec2 uv = (vec2(projected.x, -projected.y) / projected.w + 1.0) * 0.5;
	if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0 || length(uv - vec2(0.5)) >= 0.5)
		discard;

	float center = goboTransmission(uv);
	float stepSize = 0.0012;
	float edge = max(max(abs(center - goboTransmission(uv + vec2(stepSize, 0.0))), abs(center - goboTransmission(uv - vec2(stepSize, 0.0)))), max(abs(center - goboTransmission(uv + vec2(0.0, stepSize))), abs(center - goboTransmission(uv - vec2(0.0, stepSize)))));
	float alpha = smoothstep(0.06, 0.2, edge) * uPreviewColor.a;
	if (alpha <= 0.001)
		discard;
	gl_FragColor = vec4(uPreviewColor.rgb, alpha);
}
