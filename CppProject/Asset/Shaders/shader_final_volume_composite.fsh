/// shader_final_volume_composite

varying vec2 vTexCoord;

uniform sampler2D uVolumeBuffer;
uniform sampler2D uVolumeExtinctionBuffer;
uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform vec2 uVolumeBufferSize;
uniform vec2 uScreenSize;
uniform float uBlurStrength;
uniform float uNormalBufferScale;

float unpackDepth(vec4 color)
{
	return dot(color.rgb, vec3(1.0, 0.0039215689, 0.0000153787));
}

vec3 unpackNormal(vec4 color)
{
	return normalize((color.rgb / max(uNormalBufferScale, 0.0001)) * 2.0 - 1.0);
}

float depthWeight(float centerDepth, float sampleDepth)
{
	float centerScene = step(0.0001, centerDepth);
	float sampleScene = step(0.0001, sampleDepth);

	if (abs(centerScene - sampleScene) > 0.5)
	{
		float sceneDepth = max(centerDepth, sampleDepth);
		return smoothstep(0.965, 0.995, sceneDepth) * 0.35;
	}

	if (centerScene < 0.5)
		return 1.0;

	float farDepth = clamp(max(abs(centerDepth), abs(sampleDepth)), 0.0, 1.0);
	float tolerance = max(0.0025, farDepth * 0.035);
	return 1.0 - smoothstep(tolerance, tolerance * 4.0, abs(centerDepth - sampleDepth));
}

float surfaceWeight(float centerDepth, float sampleDepth, vec3 centerNormal, vec3 sampleNormal)
{
	float d = depthWeight(centerDepth, sampleDepth);
	if (d <= 0.0 || centerDepth <= 0.0001 || sampleDepth <= 0.0001)
		return d;

	return d * pow(max(dot(centerNormal, sampleNormal), 0.0), 8.0);
}

float fallbackSurfaceWeight(float centerDepth, float sampleDepth, vec3 centerNormal, vec3 sampleNormal)
{
	float centerScene = step(0.0001, centerDepth);
	float sampleScene = step(0.0001, sampleDepth);

	if (abs(centerScene - sampleScene) > 0.5)
	{
		float sceneDepth = max(centerDepth, sampleDepth);
		return smoothstep(0.965, 0.995, sceneDepth) * 0.35;
	}

	if (centerScene < 0.5)
		return 1.0;

	return pow(max(dot(centerNormal, sampleNormal), 0.0), 8.0);
}

vec4 sampleVolume(vec2 uv, float centerDepth, vec3 centerNormal, out vec4 extinctionSample)
{
	vec2 texel = 1.0 / uVolumeBufferSize;
	vec2 baseUv = (floor(uv * uVolumeBufferSize) + vec2(0.5)) * texel;
	baseUv = clamp(baseUv, texel * 0.5, vec2(1.0) - texel * 0.5);

	float blur = clamp(uBlurStrength, 0.0, 1.0);
	float neighborBlur = blur;

	vec4 total = vec4(0.0);
	vec4 totalExtinction = vec4(0.0);
	float totalWeight = 0.0;
	vec4 fallback = vec4(0.0);
	vec4 fallbackExtinction = vec4(0.0);
	float fallbackWeight = 0.0;

	// Base surface-aware 3x3 upsample (blur strength, preserves detail and edges)
	for (int y = -1; y <= 1; y++)
	{
		for (int x = -1; x <= 1; x++)
		{
			vec2 o = vec2(float(x), float(y)) * texel;
			vec2 suv = clamp(baseUv + o, texel * 0.5, vec2(1.0) - texel * 0.5);
			float d = unpackDepth(texture2D(uDepthBuffer, suv));
			vec3 n = unpackNormal(texture2D(uNormalBuffer, suv));
			float manh = abs(float(x)) + abs(float(y));
			float center = 1.0 - step(0.5, manh);
			float spatial = mix(1.0, 0.7071, step(1.5, manh));
			float blurWeight = mix(neighborBlur * spatial, 1.0, center);
			float w = blurWeight * surfaceWeight(centerDepth, d, centerNormal, n);
			float fw = fallbackSurfaceWeight(centerDepth, d, centerNormal, n);
			vec4 volume = texture2D(uVolumeBuffer, suv);
			vec4 extinction = texture2D(uVolumeExtinctionBuffer, suv);
			total += volume * w;
			totalExtinction += extinction * w;
			totalWeight += w;

			if (fw > fallbackWeight)
			{
				fallback = volume;
				fallbackExtinction = extinction;
				fallbackWeight = fw;
			}
		}
	}

	// Block edge repair: wide bilateral gather, only fired where the 3x3 found no
	// matching surface (silhouettes). Gated on low confidence so flat-surface blur is untouched.
	if (totalWeight < 0.5)
	{
		for (int i = 0; i < 24; i++)
		{
			float fi = float(i) + 0.5;
			float ang = fi * 2.39996323;
			float rr = sqrt(fi / 24.0) * 6.0;
			vec2 suv = clamp(baseUv + vec2(cos(ang), sin(ang)) * rr * texel, texel * 0.5, vec2(1.0) - texel * 0.5);
			float d = unpackDepth(texture2D(uDepthBuffer, suv));
			vec3 n = unpackNormal(texture2D(uNormalBuffer, suv));
			float w = (0.5 / (1.0 + rr)) * surfaceWeight(centerDepth, d, centerNormal, n);
			float fw = fallbackSurfaceWeight(centerDepth, d, centerNormal, n);
			vec4 volume = texture2D(uVolumeBuffer, suv);
			vec4 extinction = texture2D(uVolumeExtinctionBuffer, suv);
			total += volume * w;
			totalExtinction += extinction * w;
			totalWeight += w;
			if (fw > fallbackWeight)
			{
				fallback = volume;
				fallbackExtinction = extinction;
				fallbackWeight = fw;
			}
		}
	}

	vec4 nearestVolume = texture2D(uVolumeBuffer, baseUv);
	vec4 nearestExtinction = texture2D(uVolumeExtinctionBuffer, baseUv);
	float conf = smoothstep(0.05, 0.3, totalWeight);
	// low-confidence fallback uses best surface-matching sample, not the blocky nearest texel
	float hasFallback = step(0.0001, fallbackWeight);
	vec4 baseVolume = mix(mix(nearestVolume, fallback, hasFallback), total / max(totalWeight, 0.0001), conf);
	vec4 baseExtinction = mix(mix(nearestExtinction, fallbackExtinction, hasFallback), totalExtinction / max(totalWeight, 0.0001), conf);

	extinctionSample = baseExtinction;
	return baseVolume;
}

void main()
{
	vec4 scene = texture2D(gm_BaseTexture, vTexCoord);
	float centerDepth = unpackDepth(texture2D(uDepthBuffer, vTexCoord));
	vec3 centerNormal = unpackNormal(texture2D(uNormalBuffer, vTexCoord));
	vec4 extinction;
	vec4 volume = sampleVolume(vTexCoord, centerDepth, centerNormal, extinction);
	vec3 opticalDepth = mix(vec3(volume.a), extinction.rgb, step(0.0001, dot(extinction.rgb, vec3(1.0))));
	vec3 color = scene.rgb * exp(-clamp(opticalDepth, vec3(0.0), vec3(16.0))) + volume.rgb;
	gl_FragColor = vec4(color, scene.a);
}
