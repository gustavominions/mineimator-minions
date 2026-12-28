/// shader_final_volume_raymarch

#define MAX_VOLUME_STEPS 128
#define MAX_VOLUME_SELF_SHADOW_STEPS 6
#define VOLUME_SHADOW_FEATURE_STEP 0.15
#define VOLUME_CROSS_SHADOW_STEPS 2
#define MAX_VOLUME_CROSS_SHADOWS 4
#define MAX_VOLUME_POINT_LIGHTS 8
#define MAX_VOLUME_SPOT_LIGHTS 8
#define NUM_SUN_CASCADES 3
#define SQRT05 0.707106781
#define ONE_THIRD 0.333333333
#define ONE_HALF 0.5
#define MAX_UNIFIED_VOLUMES 16
#define VOLUME_STRIDE 23
#define MAX_VOLUME_PATH_NODES 64

varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uSunDepthBuffer0;
uniform sampler2D uSunDepthBuffer1;
uniform sampler2D uSunDepthBuffer2;
uniform sampler2D uSpotDepthBuffer;
uniform sampler2D uPointDepthBuffer;
uniform sampler2D uGoboTexture;
uniform sampler2D uSimDensityAtlas; // Pooled native R16F simulation atlases.
uniform mat4 uProjMatrixInv;
uniform mat4 uViewMatrixInv;
uniform mat4 uSunLightMatBiasMVP[NUM_SUN_CASCADES];
uniform mat4 uSpotShadowMatrix;
uniform vec3 uCameraPosition;
uniform vec2 uScreenSize;
uniform float uNear;
uniform float uFar;
uniform float uRenderDistance;
uniform float uStepCount;
uniform float uSampleIndex;
uniform float uOutputOpticalDepth;
uniform float uVolumeMarchSpan;
uniform float uSimDensityEnabled;
uniform vec4 uSimDensityAtlasInfo; // resolution, tile columns, tile rows, reserved
uniform vec4 uSimDensityPoolInfo; // pool columns, pool rows, domain atlas width, height

uniform int uVolumeCount;
uniform vec4 uVolumeData[368]; // must equal MAX_UNIFIED_VOLUMES * VOLUME_STRIDE (D3D array-size parser can't evaluate expressions)
uniform vec4 uVolumePathNodes[64]; // must equal MAX_VOLUME_PATH_NODES, shared pool: xyz = volume-local pos, w = world radius
uniform vec4 uVolumePathExtra[64]; // same pool indexing: x = point angle in radians, yzw = volume-local tangent

uniform float uVolumeJitter;
uniform float uVolumeDistanceNear;
uniform float uVolumeDistanceFar;

uniform float uTime;
uniform float uWindEnable;
uniform float uWindSpeed;
uniform float uWindStrength;
uniform vec2 uWindDirection;
uniform float uWindDirectionalSpeed;
uniform float uWindDirectionalStrength;

uniform vec4 uAmbientColor;
uniform vec4 uSunColor;
uniform vec3 uSunDirection;
uniform float uSunStrength;
uniform float uSunEnabled;
uniform float uSunShadowEnabled;
uniform float uVolumeSelfShadowEnabled;
uniform float uVolumeSelfShadowSteps;
uniform float uVolumeCrossShadowEnabled;
uniform float uSunShadowBias;
uniform float uSunNear[NUM_SUN_CASCADES];
uniform float uSunFar[NUM_SUN_CASCADES];
uniform float uSpotShadowEnabled;
uniform float uSpotShadowNear;
uniform float uSpotShadowFar;
uniform float uSpotShadowBias;
uniform float uPointShadowEnabled;
uniform vec3 uPointShadowPosition;
uniform float uPointShadowNear;
uniform float uPointShadowFar;
uniform float uPointShadowBias;
uniform float uPointShadowBufferSize;
uniform float uGoboEnabled;
uniform vec3 uGoboPosition;
uniform vec3 uGoboForward;
uniform vec3 uGoboRight;
uniform vec3 uGoboUp;
uniform float uGoboConeTangent;
uniform mat4 uGoboMatrix;
uniform vec2 uGoboScale;
uniform vec2 uGoboOffset;
uniform float uGoboRotation;
uniform float uGoboIntensity;
uniform float uGoboBlur;
uniform float uGoboEdgeFeather;
uniform bool uGoboTiling;
uniform bool uGoboInvert;

uniform int uPointLightAmount;
uniform vec4 uPointLightData[24];
uniform int uSpotLightAmount;
uniform vec4 uSpotLightData[32];

// World-to-local transform stored as 3 packed rows at b+0 to b+2
// (row-vector dot form, convention-independent so GLSL and the D3D translator wont cry like a baby)
vec3 volXformPoint(int b, vec3 p)
{
	vec4 h = vec4(p, 1.0);
	return vec3(dot(uVolumeData[b], h), dot(uVolumeData[b + 1], h), dot(uVolumeData[b + 2], h));
}

vec3 volXformDir(int b, vec3 d)
{
	vec4 h = vec4(d, 0.0);
	return vec3(dot(uVolumeData[b], h), dot(uVolumeData[b + 1], h), dot(uVolumeData[b + 2], h));
}

float volShape(int b)
{
	return floor(uVolumeData[b + 10].w + 0.5);
}

float unpackDepth(vec4 color)
{
	return dot(color.rgb, vec3(1.0, 0.0039215689, 0.0000153787));
}

vec3 goboSample(vec2 uv)
{
	if (!uGoboTiling && (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0))
		return vec3(1.0);
	vec3 gobo = texture2D(uGoboTexture, uv).rgb;
	return uGoboInvert ? vec3(1.0) - gobo : gobo;
}

vec3 goboTransmission(vec3 worldPos)
{
	if (uGoboEnabled < 0.5 || uGoboIntensity <= 0.0)
		return vec3(1.0);

	// Use the exact spotlight projection used by surface lighting. Reconstructing
	// UVs from light axes can rotate or mirror animated gobos relative to their
	// projected surface result.
	vec4 projected = uGoboMatrix * vec4(worldPos, 1.0);
	if (projected.w <= 0.0)
		return vec3(1.0);
	vec2 projectionUV = (vec2(projected.x, -projected.y) / projected.w + 1.0) * 0.5;
	vec2 uv = projectionUV;
	uv -= vec2(0.5);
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
	vec3 transmission = mix(vec3(1.0), gobo, clamp(uGoboIntensity, 0.0, 1.0));
	if (uGoboEdgeFeather > 0.0001)
	{
		float coneEdge = length(projectionUV - vec2(0.5)) * 2.0;
		float goboFade = 1.0 - smoothstep(1.0 - uGoboEdgeFeather, 1.0, coneEdge);
		transmission = mix(vec3(1.0), transmission, goboFade);
	}
	return transmission;
}

float unpackShadowDepth(vec4 color)
{
	return dot(color, vec4(1.0, 0.0039215689, 0.0000153787, 0.0000000603));
}

vec4 sunDepthBuffer(int index, vec2 coord)
{
	if (index == 0)
		return texture2D(uSunDepthBuffer0, coord);
	else if (index == 1)
		return texture2D(uSunDepthBuffer1, coord);
	else
		return texture2D(uSunDepthBuffer2, coord);
}

float transformDepth(float depth)
{
	return (uFar - (uNear * uFar) / (depth * (uFar - uNear) + uNear)) / (uFar - uNear);
}

vec3 viewPositionFromDepth(vec2 coord, float depth)
{
	vec4 pos = uProjMatrixInv * vec4(coord.x * 2.0 - 1.0, 1.0 - coord.y * 2.0, transformDepth(depth), 1.0);
	return pos.xyz / pos.w;
}

float sceneDistanceFromDepthSample(vec2 coord, float fallbackDistance)
{
	vec2 sampleCoord = clamp(coord, vec2(0.0), vec2(1.0));
	vec4 depthSample = texture2D(uDepthBuffer, sampleCoord);

	if (depthSample.a > 0.5)
	{
		float depth = clamp(unpackDepth(depthSample), 0.0, 1.0);
		return min(length(viewPositionFromDepth(sampleCoord, depth)), fallbackDistance);
	}

	return fallbackDistance;
}

float hash31(vec3 p)
{
	return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453123);
}

float interleavedGradientNoise(vec2 pixel, float sampleIndex)
{
	float n = fract(52.9829189 * fract(0.06711056 * pixel.x + 0.00583715 * pixel.y));
	return fract(n + sampleIndex * 0.61803398875);
}

float noise3DApprox(vec3 p)
{
	vec3 i = floor(p);
	vec3 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);

	float n000 = hash31(i + vec3(0.0, 0.0, 0.0));
	float n100 = hash31(i + vec3(1.0, 0.0, 0.0));
	float n010 = hash31(i + vec3(0.0, 1.0, 0.0));
	float n110 = hash31(i + vec3(1.0, 1.0, 0.0));
	float n001 = hash31(i + vec3(0.0, 0.0, 1.0));
	float n101 = hash31(i + vec3(1.0, 0.0, 1.0));
	float n011 = hash31(i + vec3(0.0, 1.0, 1.0));
	float n111 = hash31(i + vec3(1.0, 1.0, 1.0));

	float nx00 = mix(n000, n100, f.x);
	float nx10 = mix(n010, n110, f.x);
	float nx01 = mix(n001, n101, f.x);
	float nx11 = mix(n011, n111, f.x);
	float nxy0 = mix(nx00, nx10, f.y);
	float nxy1 = mix(nx01, nx11, f.y);
	return mix(nxy0, nxy1, f.z);
}

vec3 volumeNoiseRotate(vec3 p)
{
	return vec3(
		dot(p, vec3(0.00, 0.80, 0.60)),
		dot(p, vec3(-0.80, 0.36, -0.48)),
		dot(p, vec3(-0.60, -0.48, 0.64))
	);
}

vec3 volumeNoiseSeed(float seedValue)
{
	float s = fract(seedValue * 0.1031);
	return fract(vec3(s, s + 0.37, s + 0.71) * vec3(17.0, 31.0, 47.0)) * 31.0;
}

vec3 volumeWindDirection3(int b)
{
	vec3 volumeDir = uVolumeData[b + 11].xyz;
	float volumeLenSq = dot(volumeDir, volumeDir);
	if (volumeLenSq > 0.0001)
		return volumeDir / sqrt(volumeLenSq);

	vec3 globalDir = vec3(uWindDirection.x, uWindDirection.y, 0.0);
	float globalLenSq = dot(globalDir, globalDir);
	return (globalLenSq > 0.0001) ? globalDir / sqrt(globalLenSq) : vec3(1.0, 0.0, 0.0);
}

vec3 volumeFlowWarp(vec3 p, vec3 seed, float windPower, int b)
{
	float noiseSpeed = uVolumeData[b + 9].x;
	float turbulence = uVolumeData[b + 10].y;
	float t = uTime * noiseSpeed * windPower * 0.4;
	vec3 q = volumeNoiseRotate(p * 0.38 + seed * 0.071 + vec3(t, -t * 0.63, t * 0.41));
	vec3 a = vec3(
		noise3DApprox(q + vec3(17.0, 43.0, 11.0)),
		noise3DApprox(q + vec3(59.0, 13.0, 37.0)),
		noise3DApprox(q + vec3(29.0, 71.0, 5.0))
	);
	vec3 bb = vec3(
		noise3DApprox(q.yzx + vec3(47.0, 19.0, 83.0)),
		noise3DApprox(q.zxy + vec3(7.0, 61.0, 31.0)),
		noise3DApprox(q.xyz + vec3(73.0, 3.0, 53.0))
	);
	return (a - bb) * (0.65 * windPower + 0.25 * turbulence);
}

#define VOLUME_SHAPE_BOX 0.0
#define VOLUME_SHAPE_SPHERE 1.0
#define VOLUME_SHAPE_CYLINDER 2.0
#define VOLUME_SHAPE_CONE 3.0
#define VOLUME_SHAPE_ICOSPHERE 4.0
#define VOLUME_SHAPE_TORUS 5.0

float volumeIcosphereMaxPlaneDistance(vec3 localPos)
{
	const float phi = 1.618033988749895;
	const float invPhi = 0.618033988749895;
	const float invSqrt3 = 0.577350269189626;
	vec3 p = abs(localPos);
	float cubeVertexPlane = (p.x + p.y + p.z) * invSqrt3;
	float yzPlane = (phi * p.y + invPhi * p.z) * invSqrt3;
	float xyPlane = (phi * p.x + invPhi * p.y) * invSqrt3;
	float xzPlane = (invPhi * p.x + phi * p.z) * invSqrt3;
	return max(max(cubeVertexPlane, yzPlane), max(xyPlane, xzPlane));
}

float volumeInsideDistance(vec3 localPos, float shape)
{
	if (shape == VOLUME_SHAPE_SPHERE)
		return 0.5 - length(localPos);

	if (shape == VOLUME_SHAPE_CYLINDER)
		return min(0.5 - length(localPos.xy), 0.5 - abs(localPos.z));

	if (shape == VOLUME_SHAPE_CONE)
	{
		float radius = (0.5 - localPos.z) * 0.5;
		float cap = min(localPos.z + 0.5, 0.5 - localPos.z);
		return min(radius - length(localPos.xy), cap);
	}

	if (shape == VOLUME_SHAPE_ICOSPHERE)
		return 0.397327236145883 - volumeIcosphereMaxPlaneDistance(localPos);

	if (shape == VOLUME_SHAPE_TORUS)
		return 0.2 - length(vec2(length(localPos.xy) - 0.3, localPos.z));

	return 0.5 - max(max(abs(localPos.x), abs(localPos.y)), abs(localPos.z));
}

float volumeEdgeFalloff(vec3 localPos, float softness, float shape)
{
	float inside = volumeInsideDistance(localPos, shape);
	float hard = step(0.0, inside);
	float soft = smoothstep(0.0, max(softness, 0.001) * 0.5, inside);
	return mix(hard, soft, step(0.001, softness));
}

// Path mask: weight from distance to the volume's path polyline. 1.0 = unmasked.
// Returns xyz = nearest segment direction, w = mask weight. axisPoint and twist
// are the axis line point and interpolated angle there.
vec4 volumePathMask(vec3 localPos, int b, out vec3 axisPoint, out float twist)
{
	axisPoint = vec3(0.0);
	twist = 0.0;

	float count = uVolumeData[b + 19].y;
	float strength = uVolumeData[b + 19].z;

	if (count < 2.0 || strength <= 0.0)
		return vec4(0.0, 0.0, 0.0, 1.0);

	int offset = int(uVolumeData[b + 19].x);
	int n = int(count);

	// Rescale to world proportions so the metric is isotropic under non-uniform scale
	vec3 vsize = max(uVolumeData[b + 20].xyz, vec3(1e-6));
	vec3 sp = localPos * vsize;

	vec4 prev = uVolumePathNodes[offset];
	float best = 1000000.0;
	vec3 bestDir = vec3(0.0);
	// Union coverage across every segment. Nearest-point alone asks only whether the
	// closest segment contains the sample, so where the path crosses itself a point
	// inside one arm gets rejected by the other arm's radius.
	float maxCover = -1000.0;

	// End planes, built before the loop so each terminal segment can truncate its own
	// coverage. Capping after the union instead lets an end plane delete density that
	// an overlapping arm is supplying. Closed paths carry their own closing segment
	// and must not be cut at the duplicated seam.
	bool pathOpen = uVolumeData[b + 20].w < 0.5;
	vec3 nFirst = uVolumePathNodes[offset].xyz * vsize;
	vec3 nLast = uVolumePathNodes[offset + n - 1].xyz * vsize;
	vec3 eStart = uVolumePathNodes[offset + 1].xyz * vsize - nFirst;
	vec3 eEnd = nLast - uVolumePathNodes[offset + n - 2].xyz * vsize;

	for (int e = 2; e < MAX_VOLUME_PATH_NODES; e++)
	{
		if (e >= n)
			break;
		if (dot(eStart, eStart) <= 1e-12)
			eStart = uVolumePathNodes[offset + e].xyz * vsize - nFirst;
		if (dot(eEnd, eEnd) <= 1e-12)
			eEnd = nLast - uVolumePathNodes[offset + n - 1 - e].xyz * vsize;
	}

	float startLength = length(eStart);
	float endLength = length(eEnd);
	vec3 dStart = eStart / max(startLength, 1e-6);
	vec3 dEnd = eEnd / max(endLength, 1e-6);
	float roundness = clamp(uVolumeData[b + 21].x, 0.0, 1.0);

	for (int i = 1; i < MAX_VOLUME_PATH_NODES; i++)
	{
		if (i >= n)
			break;

		vec4 cur = uVolumePathNodes[offset + i];
		vec3 pa = sp - prev.xyz * vsize;
		vec3 ba = (cur.xyz - prev.xyz) * vsize;
		float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
		float d = length(pa - ba * h);

		float segRadius = max(mix(prev.w, cur.w, h), 1e-6);
		float cover = 1.0 - d / segRadius;

		// Truncate the terminal segments on their own end planes, in the same
		// normalized units as cover. Roundness pushes the plane out by one radius,
		// at which point it clears the hemisphere and cuts nothing.
		if (pathOpen && i == 1 && startLength > 1e-6)
			cover = min(cover, dot(sp - nFirst, dStart) / segRadius + roundness);
		if (pathOpen && i == n - 1 && endLength > 1e-6)
			cover = min(cover, dot(nLast - sp, dEnd) / segRadius + roundness);

		maxCover = max(maxCover, cover);

		if (d < best)
		{
			vec4 exPrev = uVolumePathExtra[offset + i - 1];
			vec4 exCur = uVolumePathExtra[offset + i];

			best = d;
			// Interpolated tangent. Segment direction is piecewise constant and
			// tears the drifting noise. Fallback keeps this non-zero.
			vec3 tangent = mix(exPrev.yzw, exCur.yzw, h);
			bestDir = dot(tangent, tangent) > 1e-12 ? tangent : (cur.xyz - prev.xyz);
			axisPoint = mix(prev.xyz, cur.xyz, h);
			twist = mix(exPrev.x, exCur.x, h);
		}

		prev = cur;
	}

	// Weight from the union so overlapping arms combine instead of one vetoing the
	// other. maxCover is 1 at a centreline, 0 at a surface, so this is the same
	// falloff band as comparing distance against radius directly.
	float feather = clamp(uVolumeData[b + 19].w, 0.0, 1.0);
	float w = smoothstep(0.0, max(feather, 0.001), maxCover);

	return vec4(bestDir, mix(1.0, w, strength));
}

vec3 volumeGradientSegment(vec4 leftStop, vec4 rightStop, float t, float interpolation)
{
	if (interpolation > 1.5)
		return leftStop.rgb;
	float span = max(rightStop.w - leftStop.w, 0.00001);
	float blend = clamp((t - leftStop.w) / span, 0.0, 1.0);
	if (interpolation > 0.5)
		blend = blend * blend * (3.0 - 2.0 * blend);
	return mix(leftStop.rgb, rightStop.rgb, blend);
}

vec3 volumeColor(vec3 localPos, int b)
{
	if (uVolumeData[b + 17].w < 0.5)
		return uVolumeData[b + 4].rgb;

	// GML pre-normalizes the direction and packs the inverse gradient extent.
	vec3 direction = uVolumeData[b + 17].xyz;
	float inverseExtent = max(uVolumeData[b + 18].z, 0.0001);
	float t = clamp(0.5 + dot(localPos, direction) * inverseExtent, 0.0, 1.0);
	vec4 stop0 = uVolumeData[b + 13];
	vec4 stop1 = uVolumeData[b + 14];
	vec4 stop2 = uVolumeData[b + 15];
	vec4 stop3 = uVolumeData[b + 16];
	float stopCount = uVolumeData[b + 18].x;
	float interpolation = uVolumeData[b + 18].y;

	if (t < stop1.w)
		return volumeGradientSegment(stop0, stop1, t, interpolation);
	if (stopCount < 2.5)
		return stop1.rgb;
	if (t < stop2.w)
		return volumeGradientSegment(stop1, stop2, t, interpolation);
	if (stopCount < 3.5)
		return stop2.rgb;
	if (t < stop3.w)
		return volumeGradientSegment(stop2, stop3, t, interpolation);
	return stop3.rgb;
}

float sampleSimDensityTexture(vec2 uv, float simulationSlot)
{
	float poolColumns = max(uSimDensityPoolInfo.x, 1.0);
	float poolRows = max(uSimDensityPoolInfo.y, 1.0);
	float poolIndex = max(floor(simulationSlot - 0.5), 0.0);
	vec2 poolCell = vec2(mod(poolIndex, poolColumns),
		floor(poolIndex / poolColumns));
	vec2 poolUv = (clamp(uv, vec2(0.0), vec2(1.0)) + poolCell) /
		vec2(poolColumns, poolRows);
	return texture2D(uSimDensityAtlas, poolUv).r;
}

float sampleSimDensitySlice(vec2 uv, float sliceIndex, float simulationSlot)
{
	float resolution = uSimDensityAtlasInfo.x;
	float columns = uSimDensityAtlasInfo.y;
	float rows = uSimDensityAtlasInfo.z;
	float tileX = mod(sliceIndex, columns);
	float tileY = floor(sliceIndex / columns);
	vec2 atlasSize = vec2(columns, rows) * resolution;
	vec2 pixel = vec2(tileX, tileY) * resolution +
		clamp(uv, vec2(0.0), vec2(1.0)) * (resolution - 1.0) + 0.5;
	return sampleSimDensityTexture(pixel / atlasSize, simulationSlot);
}

float sampleSimDensity(vec3 uvw, float simulationSlot)
{
	float slice = clamp(uvw.z, 0.0, 1.0) * (uSimDensityAtlasInfo.x - 1.0);
	float slice0 = floor(slice);
	float slice1 = min(slice0 + 1.0, uSimDensityAtlasInfo.x - 1.0);
	return mix(
		sampleSimDensitySlice(uvw.xy, slice0, simulationSlot),
		sampleSimDensitySlice(uvw.xy, slice1, simulationSlot),
		slice - slice0);
}

// emissiveField is the 0..1 shape the emission threshold cuts on
// Raw noise, not the shaped fog noise, so the cut keeps a gradient
float volumeDensity(vec3 localPos, int b, bool LOD, bool mean, out float emissiveField)
{
	float shape = volShape(b);
	float edgeSoftness = uVolumeData[b + 7].x;
	float density = uVolumeData[b + 6].x;
	float noiseAmount = uVolumeData[b + 7].y;
	float noiseScale = uVolumeData[b + 7].z;
	float noiseDetail = uVolumeData[b + 7].w;
	float noiseContrast = uVolumeData[b + 8].x;
	float noiseThreshold = uVolumeData[b + 8].y;
	float noiseSoftness = uVolumeData[b + 8].z;
	float noiseSeed = uVolumeData[b + 8].w;
	float noiseSpeed = uVolumeData[b + 9].x;
	float cutTop = uVolumeData[b + 9].y;
	float cutNoiseStrength = uVolumeData[b + 9].z;
	float cutSoftness = uVolumeData[b + 9].w;
	float windInfluence = uVolumeData[b + 10].x;
	float turbulence = uVolumeData[b + 10].y;
	float turbulenceScale = uVolumeData[b + 10].z;
	vec3 sampleScale = uVolumeData[b + 12].xyz;
	float pixelation = uVolumeData[b + 11].w;
	float pixelVariation = uVolumeData[b + 3].x;

	float edge = volumeEdgeFalloff(localPos, edgeSoftness, shape);
	if (edge <= 0.0)
	{
		emissiveField = 0.0;
		return 0.0; // outside the volume shape: skip the expensive noise entirely
	}

	vec3 pathAxisPoint;
	float pathTwist;
	vec4 pathData = volumePathMask(localPos, b, pathAxisPoint, pathTwist);
	float pathMask = pathData.w;
	if (pathMask <= 0.0)
	{
		emissiveField = 0.0;
		return 0.0; // outside the path mask: skip the expensive noise entirely
	}

	// Point angle deforms the noise coordinates: rotate the sample around the path axis
	vec3 twistedPos = localPos;
	vec3 twistAxisWorld = pathData.xyz * uVolumeData[b + 20].xyz;
	float twistAxisLenSq = dot(twistAxisWorld, twistAxisWorld);

	if (abs(pathTwist) > 0.0001 && twistAxisLenSq > 1e-12)
	{
		vec3 worldScale = max(uVolumeData[b + 20].xyz, vec3(1e-6));
		vec3 twistAxis = twistAxisWorld / sqrt(twistAxisLenSq);
		vec3 twistAxisPoint = pathAxisPoint * worldScale;
		vec3 twistRel = localPos * worldScale - twistAxisPoint;
		float tc = cos(pathTwist);
		float ts = sin(pathTwist);

		twistedPos = (twistAxisPoint + twistRel * tc + cross(twistAxis, twistRel) * ts +
			twistAxis * dot(twistAxis, twistRel) * (1.0 - tc)) / worldScale;
	}

	float simulationSlot = uVolumeData[b + 12].w;
	if (simulationSlot > 0.5 && simulationSlot <= uSimDensityEnabled)
	{
		// Sim density replaces the noise field, threshold cuts on that
		emissiveField = edge * pathMask * clamp(sampleSimDensity(
			localPos + 0.5, simulationSlot) * 2.0, 0.0, 2.0);
		return density * emissiveField;
	}

	// Noise averaged out for long shadow stretches, point sampling there draws contour lines
	if (mean)
	{
		float nMean = pow(0.5, max(noiseContrast, 0.001));
		float coverage = smoothstep(noiseThreshold - 0.25, noiseThreshold + max(noiseSoftness, 0.001) + 0.25, nMean);
		float meanTopPlane = mix(1.25, -0.25, clamp(cutTop, 0.0, 1.0));
		float meanCutSoftness = max(cutSoftness, 0.001) + abs(cutNoiseStrength) * 0.25;
		float meanTopCut = 1.0 - smoothstep(meanTopPlane - meanCutSoftness, meanTopPlane + meanCutSoftness, localPos.z + 0.5);
		emissiveField = 0.0;
		return density * edge * pathMask * meanTopCut * mix(1.0, coverage, noiseAmount);
	}

	vec3 seed = volumeNoiseSeed(noiseSeed);
	float windPower = uWindEnable * windInfluence * (uWindSpeed + uWindStrength + uWindDirectionalStrength + 0.05);
	vec3 windDir = volumeWindDirection3(b);

	// Flow along path: steer the noise drift down the tube instead of the wind vector.
	// driftDir is separate because the drift offset applies to the rotated position.
	float pathFlow = clamp(uVolumeData[b + 3].w, 0.0, 1.0);
	vec3 driftDir = windDir;

	if (pathFlow > 0.0 && uVolumeData[b + 19].y >= 2.0)
	{
		// volumePathMask returns the central-difference tangent transported from the
		// nearest path segment. Unlike the end-to-end chord, this remains non-zero at
		// a closed seam and follows curved paths locally.
		vec3 flowDir = pathData.xyz * sampleScale;
		float flowLenSq = dot(flowDir, flowDir);

		if (flowLenSq > 1e-12)
		{
			vec3 flowUnit = flowDir / sqrt(flowLenSq);
			vec3 blended = mix(windDir, flowUnit, pathFlow);
			float blendedLenSq = dot(blended, blended);

			if (blendedLenSq > 1e-6)
				windDir = blended / sqrt(blendedLenSq);

			vec3 drift = mix(driftDir, volumeNoiseRotate(flowUnit), pathFlow);
			float driftLenSq = dot(drift, drift);

			if (driftLenSq > 1e-6)
				driftDir = drift / sqrt(driftLenSq);
		}
	}
	float windTime = uTime * noiseSpeed;
	float windTravel = (windTime + uWindDirectionalSpeed * noiseSpeed) * windPower;
	float scale = max(noiseScale, 0.0001);
	// Noise pixelation(voxel), snap the noise sample onto a voxel grid in scaledPos (post scale-mode) space
	vec3 scaledPos = (twistedPos * sampleScale) * scale;
	if (pixelation > 0.0001)
	{
		float cells = mix(24.0, 4.0, clamp(pixelation, 0.0, 1.0));
		float voxel = max(scale / cells, 0.0001);
		// Additive size variation(voxel clump), bigger cells only where the cloud is dense/white. Sample a coarse
		// noise per region for the white level, little randomness, and gate by a slider bar.
		float region = voxel * 4.0;
		vec3 regionId = floor(scaledPos / region);
		float w = noise3DApprox(volumeNoiseRotate((regionId + 0.5) * region + seed));
		float score = w * 0.75 + hash31(regionId + seed * 1.7) * 0.25;
		float t = mix(1.7, 0.4, pixelVariation);
		float blockSize = voxel * (1.0 + step(t * 0.6, score) + step(t, score) * 2.0);
		scaledPos = (floor(scaledPos / blockSize) + 0.5) * blockSize;
	}

	// LOD path (self-shadow rays): skip the flow-warp + turbulence, keep octaves
	if (!LOD)
	{
		float stretch = clamp(windPower * 0.18 + turbulence * 0.08, 0.0, 0.35);
		scaledPos -= windDir * dot(scaledPos, windDir) * stretch;
		scaledPos += volumeFlowWarp(scaledPos, seed, windPower, b);
	}

	vec3 p = volumeNoiseRotate(scaledPos + seed);

	if (!LOD && turbulence > 0.001)
	{
		float ts = max(turbulenceScale, 0.0001);
		vec3 warp;
		vec3 warpP = volumeNoiseRotate(p * ts + seed * 0.13 + vec3(13.0, 37.0, 61.0) + windDir * windTravel * 0.41 + vec3(windTime * 0.31, -windTime * 0.19, windTime * 0.23) * windPower);
		warp.x = noise3DApprox(warpP + vec3(31.0, 7.0, 13.0)) - 0.5;
		warp.y = noise3DApprox(warpP + vec3(5.0, 47.0, 19.0)) - 0.5;
		warp.z = noise3DApprox(warpP + vec3(23.0, 11.0, 59.0)) - 0.5;
		p += warp * turbulence;
	}

	float detailAmount = clamp(noiseDetail, 0.0, 1.0);
	vec3 baseOffset = driftDir * windTravel;
	float baseNoise = noise3DApprox(p + baseOffset);
	float detailNoise = noise3DApprox(volumeNoiseRotate(p * 2.73 + vec3(17.0, 53.0, 29.0) + baseOffset * 1.47 + vec3(windTime * 0.17, 0.0, -windTime * 0.11))) * 0.5;
	float fineNoise = noise3DApprox(volumeNoiseRotate(p * 6.17 + vec3(43.0, 11.0, 71.0) + baseOffset * 2.31 + vec3(-windTime * 0.29, windTime * 0.13, windTime * 0.07))) * 0.25;

	float n = (baseNoise + (detailNoise + fineNoise) * detailAmount) / (1.0 + 0.75 * detailAmount);
	n = pow(clamp(n, 0.0, 1.0), max(noiseContrast, 0.001));

	float shaped = smoothstep(noiseThreshold, noiseThreshold + max(noiseSoftness, 0.001), n);

	// Top cutoff with noise
	float topH = localPos.z + 0.5;                               // 0 bottom, 1 top (Z-up)
	float topPlane = mix(1.25, -0.25, clamp(cutTop, 0.0, 1.0));  // 0 = no cut, 1 = full cut
	float topEdge = topH - (n - 0.5) * cutNoiseStrength;         // dense pokes higher
	float topCut = 1.0 - smoothstep(topPlane - max(cutSoftness, 0.001), topPlane + max(cutSoftness, 0.001), topEdge);

	float shapeBase = edge * pathMask * topCut;
	emissiveField = shapeBase * mix(1.0, n, noiseAmount);
	return density * shapeBase * mix(1.0, shaped, noiseAmount);
}

vec2 volumeIntervalNone()
{
	return vec2(1.0, 0.0);
}

vec2 volumeIntervalAll()
{
	return vec2(-100000.0, 100000.0);
}

vec2 intersectBox(vec3 origin, vec3 direction)
{
	vec3 invDir = 1.0 / (direction + sign(direction) * 0.000001 + vec3(0.000001));
	vec3 t0 = (vec3(-0.5) - origin) * invDir;
	vec3 t1 = (vec3(0.5) - origin) * invDir;
	vec3 tminv = min(t0, t1);
	vec3 tmaxv = max(t0, t1);
	float tmin = max(max(tminv.x, tminv.y), tminv.z);
	float tmax = min(min(tmaxv.x, tmaxv.y), tmaxv.z);
	return vec2(tmin, tmax);
}

vec2 intersectZSlab(vec3 origin, vec3 direction)
{
	if (abs(direction.z) < 0.000001)
		return (origin.z >= -0.5 && origin.z <= 0.5) ? volumeIntervalAll() : volumeIntervalNone();

	float t0 = (-0.5 - origin.z) / direction.z;
	float t1 = (0.5 - origin.z) / direction.z;
	return vec2(min(t0, t1), max(t0, t1));
}

vec2 intersectSphere(vec3 origin, vec3 direction)
{
	float a = dot(direction, direction);
	float b = 2.0 * dot(origin, direction);
	float c = dot(origin, origin) - 0.25;
	float disc = b * b - 4.0 * a * c;

	if (disc < 0.0 || abs(a) < 0.000001)
		return volumeIntervalNone();

	float s = sqrt(disc);
	float inv = 0.5 / a;
	return vec2((-b - s) * inv, (-b + s) * inv);
}

vec2 intersectCylinder(vec3 origin, vec3 direction)
{
	vec2 radial;
	float a = dot(direction.xy, direction.xy);
	float b = 2.0 * dot(origin.xy, direction.xy);
	float c = dot(origin.xy, origin.xy) - 0.25;

	if (abs(a) < 0.000001)
		radial = (c <= 0.0) ? volumeIntervalAll() : volumeIntervalNone();
	else
	{
		float disc = b * b - 4.0 * a * c;
		if (disc < 0.0)
			return volumeIntervalNone();

		float s = sqrt(disc);
		float inv = 0.5 / a;
		radial = vec2((-b - s) * inv, (-b + s) * inv);
	}

	vec2 z = intersectZSlab(origin, direction);
	return vec2(max(radial.x, z.x), min(radial.y, z.y));
}

vec2 volumeAddConeHit(vec2 hit, float t, bool valid)
{
	if (valid)
		return vec2(min(hit.x, t), max(hit.y, t));

	return hit;
}

vec2 intersectCone(vec3 origin, vec3 direction)
{
	vec2 hit = vec2(100000.0, -100000.0);
	float k = 0.5 - origin.z;
	float a = dot(direction.xy, direction.xy) - 0.25 * direction.z * direction.z;
	float b = 2.0 * dot(origin.xy, direction.xy) + 0.5 * k * direction.z;
	float c = dot(origin.xy, origin.xy) - 0.25 * k * k;

	if (abs(a) < 0.000001)
	{
		if (abs(b) > 0.000001)
		{
			float t = -c / b;
			float z = origin.z + direction.z * t;
			hit = volumeAddConeHit(hit, t, z >= -0.5001 && z <= 0.5001);
		}
	}
	else
	{
		float disc = b * b - 4.0 * a * c;
		if (disc >= 0.0)
		{
			float s = sqrt(disc);
			float inv = 0.5 / a;
			float t0 = (-b - s) * inv;
			float t1 = (-b + s) * inv;
			float z0 = origin.z + direction.z * t0;
			float z1 = origin.z + direction.z * t1;
			hit = volumeAddConeHit(hit, t0, z0 >= -0.5001 && z0 <= 0.5001);
			hit = volumeAddConeHit(hit, t1, z1 >= -0.5001 && z1 <= 0.5001);
		}
	}

	if (abs(direction.z) > 0.000001)
	{
		float tBase = (-0.5 - origin.z) / direction.z;
		vec3 pBase = origin + direction * tBase;
		hit = volumeAddConeHit(hit, tBase, dot(pBase.xy, pBase.xy) <= 0.2501);
	}

	return (hit.y >= hit.x) ? hit : volumeIntervalNone();
}

vec2 intersectVolume(vec3 origin, vec3 direction, float shape)
{
	// Normalize the local direction so shape intersections always see a unit vector
	float dl = max(length(direction), 1e-20);
	vec3 dn = direction / dl;

	vec2 hit;
	if (shape == VOLUME_SHAPE_SPHERE || shape == VOLUME_SHAPE_ICOSPHERE || shape == VOLUME_SHAPE_TORUS)
		hit = intersectSphere(origin, dn);
	else if (shape == VOLUME_SHAPE_CYLINDER)
		hit = intersectCylinder(origin, dn);
	else if (shape == VOLUME_SHAPE_CONE)
		hit = intersectCone(origin, dn);
	else
		hit = intersectBox(origin, dn);

	return hit / dl;
}

float rangeAttenuation(float dist, float range, float fadeSize)
{
	float safeRange = max(range, 0.0001);
	float safeFade = max(fadeSize, 0.001);
	return 1.0 - clamp((dist - safeRange * (1.0 - safeFade)) / (safeRange * safeFade), 0.0, 1.0);
}

float volumeLegacyPhase(float cosTheta, float anisotropy, float softness)
{
	float soft = clamp(softness, 0.0, 1.0);
	float exponent = mix(8.0, 2.0, soft);
	float effectiveAnisotropy = clamp(anisotropy * mix(1.0, 0.35, soft), 0.0, 1.0);
	return mix(1.0, pow(max(cosTheta, 0.0), exponent), effectiveAnisotropy);
}

float volumeHenyeyGreenstein(float cosTheta, float g)
{
	// rayDir points camera -> sample and lightDir points sample -> light, so their
	// dot product equals the cosine between the incident and camera-bound travel
	// directions. Scale normalized HG by 4*pi so isotropic g=0 remains 1.0.
	float safeG = clamp(g, -0.9, 0.9);
	float g2 = safeG * safeG;
	float denom = max(1.0 + g2 - 2.0 * safeG * clamp(cosTheta, -1.0, 1.0), 0.01);
	return (1.0 - g2) / (denom * sqrt(denom));
}

float volumePhase(float cosTheta, int b, float softness)
{
	float anisotropy = uVolumeData[b + 6].w;
	float phaseModel = floor(uVolumeData[b + 3].y + 0.5);

	// Keep the shipping forward-only power lobe exactly intact for old projects.
	if (phaseModel < 0.5)
		return volumeLegacyPhase(cosTheta, anisotropy, softness);

	// Positive primaries get a broad backward lobe. A negative primary already
	// backscatters, so its secondary is slightly tighter instead of cancelling
	// the artist's intent. The secondary weight stays below the primary weight.
	float primaryG = clamp(anisotropy, -0.9, 0.9);
	float absPrimaryG = abs(primaryG);
	float secondaryG = (primaryG < 0.0) ? -min(absPrimaryG * (1.25 - 0.25 * absPrimaryG), 0.9) : -0.5 * primaryG;
	float backscatter = clamp(uVolumeData[b + 3].z, 0.0, 0.4);
	return mix(volumeHenyeyGreenstein(cosTheta, primaryG), volumeHenyeyGreenstein(cosTheta, secondaryG), backscatter);
}

// Noise space distance per world unit along the light, 0 when the field has no small features
float volumeShadowFeatureRate(vec3 localLightStep, int b)
{
	float simulationSlot = uVolumeData[b + 12].w;
	if (simulationSlot > 0.5 && simulationSlot <= uSimDensityEnabled)
		return length(localLightStep) * max(uSimDensityAtlasInfo.x, 1.0);

	if (uVolumeData[b + 7].y <= 0.001)
		return 0.0;

	return length(localLightStep * uVolumeData[b + 12].xyz) * max(uVolumeData[b + 7].z, 0.0001);
}

float volumeSelfShadow(vec3 localPos, vec3 localLightStep, float maxDistance, int b, float shadowSteps, bool coarse)
{
	if (uVolumeSelfShadowEnabled < 0.5 || shadowSteps < 0.5)
		return 1.0;

	float shape = volShape(b);
	vec2 hit = intersectVolume(localPos, localLightStep, shape);
	// tStart is 0 for the volume being shaded (the point is inside it) and the entry
	// distance for another volume the light crosses further along
	float tStart = max(hit.x, 0.0);
	float tEnd = min(max(hit.y, 0.0), maxDistance);
	float span = tEnd - tStart;

	if (span <= 0.0001)
		return 1.0;

	float extinctionScale = max(uVolumeData[b + 6].y + uVolumeData[b + 6].z, 0.0001);
	float shadowStrength = mix(0.45, 1.35, clamp(uVolumeData[b + 7].y, 0.0, 1.0));
	float opticalDepth = 0.0;
	float steps = clamp(shadowSteps, 1.0, float(MAX_VOLUME_SELF_SHADOW_STEPS));
	bool simulationDensity = uVolumeData[b + 12].w > 0.5 && uVolumeData[b + 12].w <= uSimDensityEnabled;
	if (simulationDensity && coarse)
		steps = max(steps, 4.0);

	// Simulation density cannot use the procedural mean field. Keep its samples spread
	// across the full crossing instead of leaving a long stretch to one atlas lookup.
	float firstStep = simulationDensity ? span / steps : span / (exp2(steps) - 1.0);
	float featureRate = volumeShadowFeatureRate(localLightStep, b);
	if (!simulationDensity && featureRate > 0.0)
		firstStep = min(firstStep, VOLUME_SHADOW_FEATURE_STEP / featureRate);

	float segStart = tStart;
	float segLen = firstStep;

	// One density call per march keeps the compiled shader small, the extra pass is the final stretch
	for (int i = 0; i <= MAX_VOLUME_SELF_SHADOW_STEPS; i++)
	{
		if (segStart >= tEnd || opticalDepth * shadowStrength > 6.0) // already ~fully shadowed, stop marching
			break;

		bool last = float(i) >= steps;
		float len = last ? tEnd - segStart : min(segLen, tEnd - segStart);
		if (last && len <= firstStep * 0.5)
			break;

		vec3 p = localPos + localLightStep * (segStart + len * 0.5);
		// Stretches longer than a noise feature use the averaged field. The first step uses the
		// full field for the volume being shaded, a caster is too far away for that to show
		bool mean = last || (featureRate > 0.0 && len * featureRate > 1.0);
		float shadowEmissiveField;
		opticalDepth += volumeDensity(p, b, coarse || i > 0, mean, shadowEmissiveField) * extinctionScale * len;

		if (last)
			break;

		segStart += len;
		if (!simulationDensity)
			segLen *= 2.0;
	}

	return exp(-clamp(opticalDepth * shadowStrength, 0.0, 8.0));
}

float sunShadowVisibility(vec3 worldPos)
{
	if (uSunShadowEnabled < 0.5)
		return 1.0;

	for (int i = 0; i < NUM_SUN_CASCADES; i++)
	{
		vec4 shadowCoord4 = uSunLightMatBiasMVP[i] * vec4(worldPos, 1.0);
		vec3 shadowCoord = shadowCoord4.xyz / max(shadowCoord4.w, 0.0001);

		if (shadowCoord.x >= 0.0 && shadowCoord.y >= 0.0 && shadowCoord.z >= 0.0 &&
			shadowCoord.x <= 1.0 && shadowCoord.y <= 1.0 && shadowCoord.z <= 1.0)
		{
			float fragDepth = mix(uSunNear[i], uSunFar[i], shadowCoord.z);
			float sampleDepth = mix(uSunNear[i], uSunFar[i], unpackShadowDepth(sunDepthBuffer(i, shadowCoord.xy)));
			return (fragDepth - uSunShadowBias > sampleDepth) ? 0.0 : 1.0;
		}
	}

	return 1.0;
}

float spotShadowVisibility(vec3 worldPos)
{
	if (uSpotShadowEnabled < 0.5)
		return 1.0;

	vec4 shadowCoord = uSpotShadowMatrix * vec4(worldPos, 1.0);
	if (shadowCoord.z <= 0.0)
		return 0.0;

	vec2 uv = (vec2(shadowCoord.x, -shadowCoord.y) / shadowCoord.z + 1.0) * 0.5;
	if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0)
		return 0.0;

	float fragDepth = min(shadowCoord.z, uSpotShadowFar);
	float sampleDepth = uSpotShadowNear + unpackDepth(texture2D(uSpotDepthBuffer, uv)) * (uSpotShadowFar - uSpotShadowNear);
	return (fragDepth - uSpotShadowBias > sampleDepth) ? 0.0 : 1.0;
}

vec2 pointShadowMapCoord(vec3 worldPos, vec3 look)
{
	float tFOV = 1.0;
	vec3 toPoint = worldPos - uPointShadowPosition;
	vec3 u = vec3(-look.z * look.x, -look.z * look.y, 1.0 - look.z * look.z);
	u = normalize(u) * tFOV;
	vec3 v = vec3(u.y * look.z - look.y * u.z, u.z * look.x - look.z * u.x, u.x * look.y - look.x * u.y);
	toPoint /= max(dot(toPoint, look), 0.0001);

	vec2 coord;
	coord.x = (dot(toPoint, v) / (tFOV * tFOV) + 1.0) * 0.5;
	coord.y = (1.0 - dot(toPoint, u) / (tFOV * tFOV)) * 0.5;
	coord.x *= ONE_THIRD;
	coord.y *= ONE_HALF;
	return coord;
}

vec4 pointShadowAtlasCoord(vec3 worldPos)
{
	vec3 toLight = worldPos - uPointShadowPosition;
	vec4 lookDir = vec4(
		toLight.x / max(length(toLight.xy), 0.0001),
		toLight.y / max(length(toLight.xy), 0.0001),
		toLight.z / max(length(toLight.xz), 0.0001),
		toLight.z / max(length(toLight.yz), 0.0001)
	);

	vec2 fragCoord;
	vec2 bufferMin;

	if (lookDir.z > SQRT05 && lookDir.w > SQRT05)
	{
		fragCoord = pointShadowMapCoord(worldPos, vec3(0.0, -0.0001, 1.0));
		fragCoord.x += ONE_THIRD;
		fragCoord.y += ONE_HALF;
		bufferMin = vec2(ONE_THIRD, ONE_HALF);
	}
	else if (lookDir.z < -SQRT05 && lookDir.w < -SQRT05)
	{
		fragCoord = pointShadowMapCoord(worldPos, vec3(0.0, -0.0001, -1.0));
		fragCoord.x += ONE_THIRD * 2.0;
		fragCoord.y += ONE_HALF;
		bufferMin = vec2(ONE_THIRD * 2.0, ONE_HALF);
	}
	else if (lookDir.x > SQRT05)
	{
		fragCoord = pointShadowMapCoord(worldPos, vec3(1.0, 0.0, 0.0));
		bufferMin = vec2(0.0);
	}
	else if (lookDir.x < -SQRT05)
	{
		fragCoord = pointShadowMapCoord(worldPos, vec3(-1.0, 0.0, 0.0));
		fragCoord.x += ONE_THIRD;
		bufferMin = vec2(ONE_THIRD, 0.0);
	}
	else if (lookDir.y > SQRT05)
	{
		fragCoord = pointShadowMapCoord(worldPos, vec3(0.0, 1.0, 0.0));
		fragCoord.x += ONE_THIRD * 2.0;
		bufferMin = vec2(ONE_THIRD * 2.0, 0.0);
	}
	else
	{
		fragCoord = pointShadowMapCoord(worldPos, vec3(0.0, -1.0, 0.0));
		fragCoord.y += ONE_HALF;
		bufferMin = vec2(0.0, ONE_HALF);
	}

	return vec4(fragCoord, bufferMin);
}

float pointShadowVisibility(vec3 worldPos)
{
	if (uPointShadowEnabled < 0.5)
		return 1.0;

	float fragDepth = distance(worldPos, uPointShadowPosition);
	vec4 atlas = pointShadowAtlasCoord(worldPos);
	vec2 texelSize = vec2(1.0 / (uPointShadowBufferSize * 3.0), 1.0 / (uPointShadowBufferSize * 2.0)) * 0.5;
	vec2 uv = clamp(atlas.xy, atlas.zw + texelSize, atlas.zw + vec2(ONE_THIRD, ONE_HALF) - texelSize);
	float sampleDepth = uPointShadowNear + unpackDepth(texture2D(uPointDepthBuffer, uv)) * (uPointShadowFar - uPointShadowNear);
	return (fragDepth - uPointShadowBias > sampleDepth) ? 0.0 : 1.0;
}

vec3 volumeLocalLighting(vec3 worldPos, vec3 localPos, vec3 rayDir, int b)
{
	vec3 result = vec3(0.0);
	// Plus the final coarse sample, so 6 shadow samples costs 3 density evals per light
	float localShadowSteps = max(1.0, floor(uVolumeSelfShadowSteps * 0.4 + 0.5));

	if (uPointLightAmount > 0)
	{
		for (int i = 0; i < MAX_VOLUME_POINT_LIGHTS; i++)
		{
			if (i >= uPointLightAmount)
				break;

			vec4 data1 = uPointLightData[i * 3];
			vec4 data2 = uPointLightData[i * 3 + 1];
			vec4 data3 = uPointLightData[i * 3 + 2];
			vec3 toLight = data1.xyz - worldPos;
			float dist = length(toLight);

			if (dist > data1.w || data3.z <= 0.0)
				continue;

			float att = rangeAttenuation(dist, data1.w, data2.w);
			if (att <= 0.0)
				continue;

			float shadow = 1.0;
			if (i == 0)
			{
				shadow = pointShadowVisibility(worldPos);
				if (shadow <= 0.0)
					continue;
			}

			vec3 lightDir = toLight / max(dist, 0.0001);
			float phase = volumePhase(dot(rayDir, lightDir), b, 0.0);
			vec3 localLightStep = volXformDir(b, lightDir);
			shadow *= volumeSelfShadow(localPos, localLightStep, dist, b, localShadowSteps, false);
			result += data2.rgb * data3.z * att * phase * shadow;
		}
	}

	if (uSpotLightAmount > 0)
	{
		for (int i = 0; i < MAX_VOLUME_SPOT_LIGHTS; i++)
		{
			if (i >= uSpotLightAmount)
				break;

			vec4 data1 = uSpotLightData[i * 4];
			vec4 data2 = uSpotLightData[i * 4 + 1];
			vec4 data3 = uSpotLightData[i * 4 + 2];
			vec4 data4 = uSpotLightData[i * 4 + 3];
			vec3 fromLight = worldPos - data1.xyz;
			float dist = length(fromLight);

			if (dist > data1.w || data4.w <= 0.0)
				continue;

			vec3 coneDir = fromLight / max(dist, 0.0001);
			float coneDot = dot(coneDir, normalize(data3.xyz));
			float cone = smoothstep(data3.w, max(data3.w + 0.0001, data4.y), coneDot);
			float att = rangeAttenuation(dist, data1.w, data2.w) * cone;
			if (att <= 0.0)
				continue;

			float shadow = 1.0;
			if (i == 0)
			{
				shadow = spotShadowVisibility(worldPos);
				if (shadow <= 0.0)
					continue;
			}

			vec3 gobo = goboTransmission(worldPos);
			if (max(max(gobo.r, gobo.g), gobo.b) <= 0.0)
				continue;

			vec3 lightDir = -coneDir;
			float spotSoftness = clamp((data4.y - data3.w) / max(1.0 - data3.w, 0.0001), 0.0, 1.0);
			float phase = volumePhase(dot(rayDir, lightDir), b, spotSoftness);
			vec3 localLightStep = volXformDir(b, lightDir);
			shadow *= volumeSelfShadow(localPos, localLightStep, dist, b, localShadowSteps, false);
			result += data2.rgb * data4.w * att * phase * shadow * gobo;
		}
	}

	return result;
}

vec3 volumeLighting(vec3 worldPos, vec3 localPos, vec3 rayDir, vec3 sunDir, int b, float crossShadow)
{
	vec3 sunLight = vec3(0.0);

	// Sun + ambient (include the sun self-shadow march) only when the sun is active for this pass.
	// The per light additive passes set the sun to 0, so this skips a wasted 6-step march there.
	if (uSunEnabled > 0.5)
	{
		float phase = volumePhase(dot(rayDir, sunDir), b, 0.0);
		vec3 baseSunColor = uSunColor.rgb * uSunStrength * phase;
		// crossShadow holds what the other volumes block, marched once per step for all of them
		vec3 sunLocalStep = volXformDir(b, sunDir);
		float selfShadow = volumeSelfShadow(localPos, sunLocalStep, uFar, b, uVolumeSelfShadowSteps, false);
		float ambientOcclusion = mix(1.0, max(selfShadow, 0.2), uVolumeSelfShadowEnabled * 0.55);
		sunLight = max(uAmbientColor.rgb * ambientOcclusion + baseSunColor * sunShadowVisibility(worldPos) * selfShadow * crossShadow, vec3(0.0));
	}

	vec3 localLight = max(volumeLocalLighting(worldPos, localPos, rayDir, b), vec3(0.0));
	return clamp(sunLight + localLight, vec3(0.0), vec3(16.0));
}

void main()
{
	vec3 farView = viewPositionFromDepth(vTexCoord, 1.0);
	vec4 farWorld4 = uViewMatrixInv * vec4(farView, 1.0);
	vec3 rayDir = normalize((farWorld4.xyz / farWorld4.w) - uCameraPosition);

	float renderDistance = max(uRenderDistance, 0.0);
	float sceneDistance = sceneDistanceFromDepthSample(vTexCoord, renderDistance);

	// Union march interval across all volumes
	float tStart = 100000.0;
	float tEnd = 0.0;
	float volumeDistanceNear = max(uVolumeDistanceNear, 0.0);
	float volumeDistanceFar = max(uVolumeDistanceFar, 0.0);
	if (volumeDistanceFar > 0.0001)
		volumeDistanceFar = max(volumeDistanceFar, volumeDistanceNear);
	float rayVolumeCount = 0.0;
	float raySimulationCount = 0.0;
	for (int vi = 0; vi < MAX_UNIFIED_VOLUMES; vi++)
	{
		if (vi >= uVolumeCount)
			break;

		int b = vi * VOLUME_STRIDE;
		vec3 lo = volXformPoint(b, uCameraPosition);
		vec3 ls = volXformDir(b, rayDir);
		vec2 hit = intersectVolume(lo, ls, volShape(b));
		float hitStart = max(max(hit.x, 0.0), volumeDistanceNear);
		float hitEnd = min(hit.y, sceneDistance);
		if (volumeDistanceFar > 0.0001)
			hitEnd = min(hitEnd, volumeDistanceFar);
		if (hitEnd > hitStart)
		{
			tStart = min(tStart, hitStart);
			tEnd = max(tEnd, hitEnd);
			rayVolumeCount += 1.0;
			float simulationSlot = uVolumeData[b + 12].w;
			if (simulationSlot > 0.5 && simulationSlot <= uSimDensityEnabled)
				raySimulationCount += 1.0;
		}
	}

	if (uVolumeCount <= 0 || tEnd <= tStart)
	{
		gl_FragData[0] = vec4(0.0);
		gl_FragData[1] = vec4(0.0);
		gl_FragData[2] = vec4(0.0);
	}
	else
	{
		float steps = clamp(uStepCount, 1.0, float(MAX_VOLUME_STEPS));
		float jitter = mix(0.5, interleavedGradientNoise(vTexCoord * uScreenSize, uSampleIndex), clamp(uVolumeJitter, 0.0, 1.0));
		// Distance-adaptive geometric grid. Fine near camera, coarse far. Positions are a global
		// function of world distance so they match across pixels (no seam), the fine near region
		// samples short geometry clipped chords well (no outline), coarse far still reaches distant fog.
		float tNear = max(uNear, 1.0);
		float tFar = max(uRenderDistance, tNear * 2.0);
		float logRatio = log(tFar / tNear) / steps;
		float ratioM1 = exp(logRatio) - 1.0;
		float eStart = floor(log(max(tStart, tNear) / tNear) / logRatio);
		// Compact solver fields use interval-uniform samples so thin plumes are not skipped.
		float uniformStepLen = (tEnd - tStart) / steps;
		// Uniform stepping is important for compact solver fields, but applying it
		// across a mixed procedural/simulated union can spread the samples over a
		// distant procedural volume and skip a thin plume. Only use it when every
		// volume hit by this pixel is backed by a ready simulation atlas.
		float simulatedMarch = step(0.5, raySimulationCount) *
			step(rayVolumeCount - 0.5, raySimulationCount);

		vec3 radiance = vec3(0.0);
		// Tracked separately so the glow pass can bloom it
		vec3 emission = vec3(0.0);
		float opticalDepth = 0.0;
		vec3 opticalDepthColor = vec3(0.0);
		vec3 sunDir = normalize(uSunDirection);

		for (int i = 0; i < MAX_VOLUME_STEPS; i++)
		{
			float geometricT = tNear * exp((eStart + float(i) + jitter) * logRatio);
			float uniformT = tStart + (float(i) + jitter) * uniformStepLen;
			float t = mix(geometricT, uniformT, simulatedMarch);
			if (t > tEnd)
				break;

			float stepLen = mix(t * ratioM1, uniformStepLen, simulatedMarch);
			vec3 worldPos = uCameraPosition + rayDir * t;
			vec3 transmittance = exp(-opticalDepthColor);

			// Early ray termination, once every channel is opaque, remaining steps add nothing
			if (max(max(transmittance.r, transmittance.g), transmittance.b) < 0.005)
				break;

			// Each volume blocks the sun the same way for every volume shaded at this point, so
			// march the casters once here instead of once per shaded volume
			float crossShadows[MAX_UNIFIED_VOLUMES];
			bool crossReady = false;

			float stepSigmaTRaw = 0.0;
			vec3 stepSigmaTColor = vec3(0.0);
			vec3 stepEmissionCoefficient = vec3(0.0);
			vec3 stepGlowEmissionCoefficient = vec3(0.0);

			for (int vi = 0; vi < MAX_UNIFIED_VOLUMES; vi++)
			{
				if (vi >= uVolumeCount)
					break;

				int b = vi * VOLUME_STRIDE;
				vec3 localPos = volXformPoint(b, worldPos);
				float emissiveField;
				float d = volumeDensity(localPos, b, false, false, emissiveField);

				if (d <= 0.000001)
					continue;

				float crossShadow = 1.0;
				if (uVolumeCrossShadowEnabled > 0.5 && uSunEnabled > 0.5 &&
					uSunStrength > 0.0 && dot(uSunColor.rgb, vec3(1.0)) > 0.0 &&
					uVolumeSelfShadowEnabled > 0.5)
				{
					if (!crossReady)
					{
						crossReady = true;
						int crossCasterCount = 0;
						for (int cj = 0; cj < MAX_UNIFIED_VOLUMES; cj++)
						{
							crossShadows[cj] = 1.0;
							if (cj >= uVolumeCount || crossCasterCount >= MAX_VOLUME_CROSS_SHADOWS)
								continue;

							int cb = cj * VOLUME_STRIDE;
							if (uVolumeData[cb + 22].y <= 0.5 || uVolumeData[cb + 6].x <= 0.0)
								continue;

							vec3 casterPos = volXformPoint(cb, worldPos);
							vec3 casterLightStep = volXformDir(cb, sunDir);
							vec2 casterHit = intersectVolume(casterPos, casterLightStep, volShape(cb));
							if (min(max(casterHit.y, 0.0), uFar) - max(casterHit.x, 0.0) <= 0.0001)
								continue;

							crossShadows[cj] = volumeSelfShadow(casterPos, casterLightStep,
								uFar, cb, float(VOLUME_CROSS_SHADOW_STEPS), true);
							crossCasterCount++;
						}
					}

					for (int cj = 0; cj < MAX_UNIFIED_VOLUMES; cj++)
					{
						if (cj != vi)
							crossShadow *= crossShadows[cj];
					}
				}

				float sigmaS = d * uVolumeData[b + 6].y;
				float sigmaA = d * uVolumeData[b + 6].z;
				float sigmaTRaw = sigmaS + sigmaA;
				float sigmaT = max(sigmaTRaw, 0.000001);
				vec3 absorptionTint = vec3(1.0) + (vec3(1.0) - clamp(uVolumeData[b + 5].rgb, vec3(0.0), vec3(1.0))) * 0.75;
				vec3 sigmaTColor = vec3(sigmaS) + sigmaA * absorptionTint;
				float segmentDepth = sigmaTRaw * stepLen;
				float segmentCoverage = 1.0 - exp(-segmentDepth);
				float segmentScatter = segmentCoverage * (sigmaS / sigmaT);

				vec3 volColor = volumeColor(localPos, b);
				vec3 lightColor = volumeLighting(worldPos, localPos, rayDir, sunDir, b, crossShadow);
				radiance += transmittance * segmentScatter * lightColor * volColor;

				// Self-emission. Strength is zeroed by GML outside the base pass
				// High threshold leaves only the dense core lit
				float emissiveStrength = uVolumeData[b + 5].w;
				if (emissiveStrength > 0.0)
				{
					float emissiveThreshold = uVolumeData[b + 4].w;
					float emissiveMask = smoothstep(emissiveThreshold, emissiveThreshold + max(uVolumeData[b + 18].w, 0.001), emissiveField);
					if (emissiveMask > 0.0)
					{
						vec3 emissionCoefficient = d * emissiveMask * emissiveStrength * uVolumeData[b + 21].yzw;
						stepEmissionCoefficient += emissionCoefficient;

						// Object glow toggle, same gate as uGlowEnabled on meshes
						if (uVolumeData[b + 22].x > 0.5)
							stepGlowEmissionCoefficient += emissionCoefficient;
					}
				}

				stepSigmaTRaw += sigmaTRaw;
				stepSigmaTColor += sigmaTColor;
			}

			// Integrate the combined emission of overlapping Volumes through their
			// combined, color-aware extinction. A transparent medium uses the
			// analytic zero-extinction limit instead of suppressing emission.
			if (max(max(stepEmissionCoefficient.r, stepEmissionCoefficient.g), stepEmissionCoefficient.b) > 0.0)
			{
				vec3 emissionIntegral = vec3(stepLen);
				if (stepSigmaTRaw > 0.000001)
					emissionIntegral = (vec3(1.0) - exp(-stepSigmaTColor * stepLen)) / max(stepSigmaTColor, vec3(0.000001));
				radiance += transmittance * stepEmissionCoefficient * emissionIntegral;
				emission += transmittance * stepGlowEmissionCoefficient * emissionIntegral;
			}

			opticalDepth += stepSigmaTRaw * stepLen;
			opticalDepthColor += stepSigmaTColor * stepLen;
		}

		float depthOutput = clamp(uOutputOpticalDepth, 0.0, 1.0);
		gl_FragData[0] = vec4(radiance, opticalDepth * depthOutput);
		gl_FragData[1] = vec4(opticalDepthColor * depthOutput, opticalDepth * depthOutput);
		gl_FragData[2] = vec4(emission, 1.0);
	}
}
