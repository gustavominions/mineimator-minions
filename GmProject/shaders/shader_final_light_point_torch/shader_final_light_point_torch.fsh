#define SQRT05 0.707106781
#define PI 3.14159265
#define NOISE_SAMPLES 16.0
#define GOLDEN_ANGLE 2.399963

uniform sampler2D uTexture; // static
uniform int uIsSky;
uniform int uMirrorClipEnabled;
uniform vec4 uMirrorClipPlane;
uniform int uIsWater;

uniform float uSampleIndex;
uniform int uAlphaHash;

uniform vec3 uLightPosition; // static
uniform vec4 uLightColor; // static
uniform float uLightStrength; // static
uniform float uLightNear; // static
uniform float uLightFar; // static
uniform float uLightFadeSize; // static
uniform vec3 uShadowPosition; // static
uniform float uLightSpecular;
uniform float uLightSize;
uniform float uNormalStrength;
uniform float uBias;
uniform vec2 uKernel2D;
uniform bool uIgnore;
uniform bool uParaboloid;

uniform sampler2D uDepthBuffer; // static
uniform float uDepthBufferSize; // static

uniform vec3 uCameraPosition; // static

uniform sampler2D uTextureMaterial; // static
uniform sampler2D uTextureNormal; // static
uniform int uMaterialFormat;
uniform float uDefaultEmissive;
uniform float uDefaultSubsurface;
uniform float uRoughness;
uniform float uMetallic;
uniform float uEmissive;

uniform float uSSS;
uniform vec3 uSSSRadius;
uniform vec4 uSSSColor;
uniform float uSSSStrength;
uniform float uSSSSharpness;
uniform float uSSSDesaturation;
uniform float uSSSColorThreshold;
uniform float uAbsorption;
uniform float uSSSHighlight;
uniform float uSSSHighlightStrength;
uniform float uSSSHighlightSharpness;
uniform float uSSSHighlightColorThreshold;
uniform float uSSSHighlightDesaturation;
uniform bool uSSSHighQuality;
uniform int uSSSLegacy;
uniform int uSSSClosed;
uniform float uShadowBlurSample;

varying vec3 vPosition;
varying vec3 vNormal;
varying vec3 vTangent;
varying mat3 vTBN;
varying vec2 vTexCoord;
varying vec4 vCustom;
varying vec4 vColor;

// Improved noise functions
float hash(vec2 c)
{
	return fract(10000.0 * sin(17.0 * c.x + 0.1 * c.y) *
	(0.1 + abs(sin(13.0 * c.y + c.x))));
}

float noise(vec2 p)
{
    vec2 ip = floor(p);
    vec2 u = fract(p);
    u = u*u*(3.0-2.0*u);
    
    float res = mix(mix(hash(ip), hash(ip+vec2(1.0,0.0)), u.x), mix(hash(ip+vec2(0.0,1.0)), hash(ip+vec2(1.0,1.0)), u.x), u.y);
    return res*res;
}

// Fresnel and PBR functions
float fresnelSchlickRoughness(float cosTheta, float F0, float roughness)
{
    return F0 + (max((1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float distributionGGX(vec3 N, vec3 H, float roughness)
{
    float a2 = roughness * roughness * roughness * roughness;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom);
}

float geometrySchlickGGX(float NdotV, float roughness)
{
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness)
{
    return geometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
            geometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

// Normal mapping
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

// Depth buffer handling
float unpackDepth(vec4 enc)
{
    return dot(enc, vec4(
        1.0,
        1.0/255.0,
        1.0/65025.0,
        1.0/16581375.0
    ));
}

vec2 getShadowMapCoord(vec3 look)
{
    float tFOV = tan(PI / 4.0);
    vec3 u, v, toPoint = vPosition - uShadowPosition;
    vec2 coord;
    
    look = normalize(look);
    u = vec3(-look.z * look.x, -look.z * look.y, 1.0 - look.z * look.z);
    u = normalize(u) * tFOV; 
    v = normalize(cross(u, look)) * tFOV;
    
    toPoint /= dot(toPoint, look);
    coord.x = dot(toPoint, v) / (2.0 * tFOV) + 0.5;
    coord.y = 0.5 - dot(toPoint, u) / (2.0 * tFOV);
    
    coord.x /= 3.0;
    coord.y *= 0.5;
    coord = clamp(coord, 0.001, 0.999);
    
    return coord;
}

vec4 getFilteredDepth(vec2 uv, vec2 uvMin)
{
    float samples = 0.0;
    vec2 sampleuv, uvMax, texelOffset;
    vec4 color = vec4(0.0);
	if (!uParaboloid) {
		texelOffset = vec2((1.0/vec2(uDepthBufferSize * 3.0, uDepthBufferSize * 2.0)) * 0.5);
		uvMax = uvMin + vec2(1.0/3.0, 0.5);
	}
	else
	{
		texelOffset = vec2(1.0 / uDepthBufferSize, 1.0 / (uDepthBufferSize * 2.0)) * 0.5;
		uvMax = uvMin + vec2(1.0, 0.5);
	}
    
    // Top left
    sampleuv = uv - texelOffset.x;
    if (sampleuv.x > uvMin.x && sampleuv.x < uvMax.x &&
        sampleuv.y > uvMin.y && sampleuv.y < uvMax.y) {
        color += texture2D(uDepthBuffer, sampleuv);
        samples += 1.0;
    }
    
    // Top right
    sampleuv.y = uv.y - texelOffset.x;
    sampleuv.x = uv.x + texelOffset.y;
    if (sampleuv.x > uvMin.x && sampleuv.x < uvMax.x &&
        sampleuv.y > uvMin.y && sampleuv.y < uvMax.y) {
        color += texture2D(uDepthBuffer, sampleuv);
        samples += 1.0;
    }
    
    // Bottom left
    sampleuv.y = uv.y + texelOffset.x;
    sampleuv.x = uv.x - texelOffset.y;
    if (sampleuv.x > uvMin.x && sampleuv.x < uvMax.x &&
        sampleuv.y > uvMin.y && sampleuv.y < uvMax.y) {
        color += texture2D(uDepthBuffer, sampleuv);
        samples += 1.0;
    }
    
    // Bottom right
    sampleuv = uv + texelOffset;
    if (sampleuv.x > uvMin.x && sampleuv.x < uvMax.x &&
        sampleuv.y > uvMin.y && sampleuv.y < uvMax.y) {
        color += texture2D(uDepthBuffer, sampleuv);
        samples += 1.0;
    }
    
    return color / samples;
}

// Closed objects (cubes, skin parts) only take light in through their own body. Light that
// reaches a pixel's inner side came through transparent texels and must not scatter out through
// it (#2247). Returns 1 when a shadow map depth shows that. With culled backfaces (uSSSClosed 1)
// the inner faces are not in the shadow map, so a hole shows a surface clearly behind the pixel
// and thin edges stay lit. With backfaces (2) the hole shows this surface itself, which only the
// shader's own "no thickness" threshold can catch
float sssThroughHole(float fragDepth, float depth, float zeroThickness, float bias)
{
    if (uSSSClosed == 1)
        return (depth > fragDepth + bias) ? 1.0 : 0.0;

    return (depth >= fragDepth - zeroThickness) ? 1.0 : 0.0;
}

// Neighbouring shadow texel test (culled backfaces only): a surface thicker than the SSS radius
// in front passes no light either, so it does not count as the solid edge of an outline. This keeps
// the rim of a hole dark while outlines, where one texel spills past the object, keep their glow
float sssNeighbourHole(float fragDepth, float depth, float zeroThickness, float bias, float radius)
{
    return max(sssThroughHole(fragDepth, depth, zeroThickness, bias), (fragDepth - depth > radius) ? 1.0 : 0.0);
}

// Shadow map depth for the closed-object test, kept inside this light direction's buffer region
float sssClosedDepth(vec2 coord, vec2 uvMin)
{
    vec2 uvMax = uvMin + (uParaboloid ? vec2(1.0, 0.5) : vec2(1.0 / 3.0, 0.5));
    return uLightNear + (uLightFar - uLightNear) * unpackDepth(getFilteredDepth(clamp(coord, uvMin + vec2(0.001), uvMax - vec2(0.001)), uvMin));
}

// 0 when shadow map depths show light reaching this pixel's inner side. Without backfaces the 4
// neighbouring texels must agree, which keeps the glow on outlines, where one texel spills past the
// object. With backfaces the inner wall is in the map and neighbours on it can sit slightly in front
float sssClosedEntry(vec2 coord, vec2 uvMin, float fragDepth, float zeroThickness, float bias, float radius)
{
    float hole = sssThroughHole(fragDepth, sssClosedDepth(coord, uvMin), zeroThickness, bias);
    if (uSSSClosed == 2 || hole < 0.5)
        return 1.0 - hole;

    vec2 texel = uParaboloid ? vec2(1.0 / uDepthBufferSize, 1.0 / (uDepthBufferSize * 2.0)) : (1.0 / vec2(uDepthBufferSize * 3.0, uDepthBufferSize * 2.0));
    hole *= sssNeighbourHole(fragDepth, sssClosedDepth(coord + vec2(texel.x, 0.0), uvMin), zeroThickness, bias, radius);
    hole *= sssNeighbourHole(fragDepth, sssClosedDepth(coord - vec2(texel.x, 0.0), uvMin), zeroThickness, bias, radius);
    hole *= sssNeighbourHole(fragDepth, sssClosedDepth(coord + vec2(0.0, texel.y), uvMin), zeroThickness, bias, radius);
    hole *= sssNeighbourHole(fragDepth, sssClosedDepth(coord - vec2(0.0, texel.y), uvMin), zeroThickness, bias, radius);
    return 1.0 - hole;
}

// Shadow calculation with subsurface scattering
float calculateShadow(vec2 fragCoord, vec2 bufferMin, float fragDepth, vec2 planeSlope, float bias, float att, out vec3 subsurf, out vec3 subsurfHighlight, float sss)
{
    float shadow = 0.0;
    float weightSum = 0.0;
    subsurf = vec3(0.0);
    subsurfHighlight = vec3(0.0);
    
	if (!uIgnore)
	{
	    if (uLightSize > 0.0001)
		{
	        float texelsize = uLightSize / uKernel2D[1] / 3.0;
		
	        for (int i = 0; i < 128; i++)
			{
				if (i > int(uShadowBlurSample))
					break;
				// Golden Sampling
				float r = sqrt(float(i)+0.5) / sqrt(float(uShadowBlurSample));
				float theta = float(i) * GOLDEN_ANGLE + uKernel2D[0];

				vec2 sampleOffset = vec2(cos(theta), sin(theta)) * r * texelsize;
	            vec2 sampleCoord = fragCoord + sampleOffset;

	            vec2 clampedCoord = clamp(
	                sampleCoord,
	                bufferMin + vec2(0.001),
	                bufferMin + vec2(1.0 / 3.0 - 0.001, 0.5 - 0.001)
	            );

	            float sampleDepth = uLightNear + (uLightFar - uLightNear) *
	                              unpackDepth(getFilteredDepth(clampedCoord, bufferMin));

	            // The samples spread over the rasterised triangle, which is tilted towards the light
	            // by its own (flat) slope. Samples towards the light read the triangle itself closer
	            // than this pixel, so a tilted triangle shadows part of itself, and with smooth
	            // normals that self-shadow steps once per facet. Each sample is compared against the
	            // triangle's plane instead, only where the plane is closer to the light, so no
	            // shadow is added and occluders in front of the plane stay
	            float planeOffset = min(dot(planeSlope, clampedCoord - fragCoord), 0.0);
	            float shadowTest = smoothstep(bias * 0.5, bias * 1.25, fragDepth + planeOffset - sampleDepth);
	            float weight = 1.0 - smoothstep(0.0, uLightSize, length(sampleOffset));
            
	            shadow += (1.0 - shadowTest) * weight;
	            weightSum += weight;

	            // Subsurface scattering
	            if (uSSSLegacy < 1 && uSSSHighQuality && sss > 0.001) {
	                vec3 rad, dis, falloff;
                
	                // Main SSS
	                if (uSSSStrength > 0.01) {
	                    rad = uSSSRadius * sss;
	                    dis = vec3((fragDepth + bias) - sampleDepth) / 
	                         (mix(uLightColor.rgb, vec3(1.0), uSSSColorThreshold) * uLightStrength * rad);
                    
	                    if (fragDepth - (bias * 0.1) <= sampleDepth)
	                        dis = vec3(0.0);
                    
	                    falloff = pow(max(1.0 - pow(dis / rad, vec3(uSSSSharpness)), 0.0), 
	                             vec3(uSSSSharpness * 0.5));
	                    subsurf += (falloff / (pow(dis, vec3(2.0)) + 1.0) * att * weight) * uSSSStrength;
	                }
                
	                // Highlight SSS
	                if (uSSSHighlightStrength > 0.01) {
	                    rad = uSSSRadius * sss * (1.0 - uSSSHighlight);
	                    dis = vec3((fragDepth + bias) - sampleDepth) / 
	                         (mix(uLightColor.rgb, vec3(1.0), uSSSHighlightColorThreshold) * uLightStrength * rad);
                    
	                    if (fragDepth - (bias * 0.1) <= sampleDepth)
	                        dis = vec3(0.0);
                    
	                    falloff = pow(max(1.0 - pow(dis / rad, vec3(uSSSHighlightSharpness)), 0.0), 
	                             vec3(uSSSHighlightSharpness * 0.5));
	                    subsurfHighlight += (falloff / (pow(dis, vec3(2.0)) + 1.0) * att * weight) * uSSSHighlightStrength;
	                }
	            }
	        }
        
	        if (weightSum > 0.0) {
	            shadow /= weightSum;
	            if (uSSSLegacy < 1 && uSSSHighQuality && sss > 0.001) {
	                subsurf /= weightSum;
	                subsurfHighlight /= weightSum;
	            }
	        } else {
	            shadow = 1.0;
	        }
	    } else {
	        float sampleDepth = uLightNear + (uLightFar - uLightNear) * 
	                          unpackDepth(getFilteredDepth(fragCoord, bufferMin));
	        shadow = ((fragDepth - bias) > sampleDepth) ? 0.0 : 1.0;
	    }
	}

    return shadow;
}

// Material properties
void getMaterial(out float roughness, out float metallic, out float emissive, out float F0, out float sss)
{
    vec4 matColor = texture2D(uTextureMaterial, vTexCoord);
    
    if (uMaterialFormat == 2) { // LabPBR
        if (matColor.g > 0.898) { // Metallic
            metallic = 1.0; F0 = 1.0; sss = 0.0;
        } else { // Non-metallic
            metallic = 0.0; F0 = matColor.g;
            sss = (matColor.b > 0.255 ? (((matColor.b - 0.255) / 0.745) * max(uSSS, uDefaultSubsurface)) : 0.0);
        }
        roughness = pow(1.0 - matColor.r, 2.0);
        emissive = (matColor.a < 1.0 ? matColor.a /= 0.9961 : 0.0) * uDefaultEmissive;
        return;
    }
    
    if (uMaterialFormat == 1) { // SEUS
        roughness = (1.0 - matColor.r);
        metallic = matColor.g;
        emissive = (matColor.b * uDefaultEmissive);
    } else { // No map
        roughness = uRoughness;
        metallic = uMetallic;
        emissive = max(uEmissive, vCustom.z * uDefaultEmissive);
    }
    
    F0 = mix(0.0, 1.0, metallic);
    sss = max(uSSS, vCustom.w * uDefaultSubsurface);
}

// Subsurface scattering
float CSPhase(float dotView, float scatter)
{
    float scatter2 = scatter * scatter;
    float numerator = 3.0 * (1.0 - scatter2) * (1.0 + dotView);
    float denominator = 2.0 * (2.0 + scatter2);
    float root = 1.0 + scatter2 - 2.0 * scatter * dotView;
    return numerator / (denominator * root * sqrt(root));
}

float legacyHighlightPhase(float dotView)
{
    // The UI's 0% Highlight maps to scatter == 1.0 and disables the legacy highlight.
    if (uSSSHighlight >= 0.9999)
        return 0.0;

    return CSPhase(clamp(dotView, -1.0, 1.0), clamp(uSSSHighlight, -0.9999, 0.9999));
}

// Pre-2.0 subsurface falloff, fixed 4.0/2.0 exponents and no color threshold
vec3 legacySSS(float fragDepth, float sampleDepth, float sssBias, float sss, float att)
{
    vec3 rawRad = uSSSRadius * sss;
    vec3 lightScale = uLightColor.rgb * uLightStrength;
    vec3 validChannel = step(vec3(0.0001), rawRad) * step(vec3(0.0001), lightScale);
    vec3 rad = max(rawRad, vec3(0.0001));
    vec3 dis = vec3((fragDepth + sssBias) - sampleDepth) / (max(lightScale, vec3(0.0001)) * rad);

    if ((fragDepth - (sssBias * 0.01)) <= sampleDepth)
        dis = vec3(0.0);

    return pow(max(1.0 - pow(dis / rad, vec3(4.0)), 0.0), vec3(2.0)) / (pow(dis, vec3(2.0)) + 1.0) * att * validChannel;
}

vec2 getParaboloidCoord(vec3 worldPos, out vec2 bufferMin)
{
    vec3 L = worldPos - uShadowPosition;
    float dist = length(L);
    L /= dist;

    int hemisphere = 0;

    if (L.z < 0.0)
    {
        hemisphere = 1;
        L.z = -L.z;
    }

    float denom = max(L.z + 1.0, 0.0001);
    float m = 2.0 / denom;

    vec2 uv = L.xy * m;
    uv = uv * 0.5 + 0.5;

    if (hemisphere == 0)
    {
        bufferMin = vec2(0.0, 0.0);
        uv.y *= 0.5;
    }
    else
    {
        bufferMin = vec2(0.0, 0.5);
        uv.y = uv.y * 0.5 + 0.5;
    }

    return clamp(uv, bufferMin + 0.001, bufferMin + vec2(1.0, 0.5) - 0.001);
}

// Shadow map coordinate of this pixel in the paraboloid or cube atlas, and the region of its face
vec2 pointShadowCoord(out vec2 bufferMin)
{
	if (uParaboloid)
		return getParaboloidCoord(vPosition, bufferMin);
	
	vec3 toLight = vPosition - uShadowPosition;
	vec4 lookDir = vec4(
		toLight.x / distance(vPosition.xy, uShadowPosition.xy),
		toLight.y / distance(vPosition.xy, uShadowPosition.xy),
		toLight.z / distance(vPosition.xz, uShadowPosition.xz),
		toLight.z / distance(vPosition.yz, uShadowPosition.yz)
	);
	
	// Determine shadow map face
	vec2 fragCoord;
	if (lookDir.z > SQRT05 && lookDir.w > SQRT05) { // Z+
		fragCoord = getShadowMapCoord(vec3(0.0, -0.0001, 1.0));
		fragCoord.x += 1.0/3.0;
		fragCoord.y += 0.5;
		bufferMin = vec2(1.0/3.0, 0.5);
	} else if (lookDir.z < -SQRT05 && lookDir.w < -SQRT05) { // Z-
		fragCoord = getShadowMapCoord(vec3(0.0, -0.0001, -1.0));
		fragCoord.x += 2.0/3.0;
		fragCoord.y += 0.5;
		bufferMin = vec2(2.0/3.0, 0.5);
	} else if (lookDir.x > SQRT05) { // X+
		fragCoord = getShadowMapCoord(vec3(1.0, 0.0, 0.0));
		bufferMin = vec2(0.0);
	} else if (lookDir.x < -SQRT05) { // X-
		fragCoord = getShadowMapCoord(vec3(-1.0, 0.0, 0.0));
		fragCoord.x += 1.0/3.0;
		bufferMin = vec2(1.0/3.0, 0.0);
	} else if (lookDir.y > SQRT05) { // Y+
		fragCoord = getShadowMapCoord(vec3(0.0, 1.0, 0.0));
		fragCoord.x += 2.0/3.0;
		bufferMin = vec2(2.0/3.0, 0.0);
	} else { // Y-
		fragCoord = getShadowMapCoord(vec3(0.0, -1.0, 0.0));
		fragCoord.y += 0.5;
		bufferMin = vec2(0.0, 0.5);
	}
	return fragCoord;
}

// Depth change of this triangle per shadow map UV unit, from the screen-space derivatives of
// its shadow map coordinates (receiver plane). Zero when the pixel footprint is degenerate,
// such as a triangle seen edge-on.
vec2 receiverPlaneSlope(vec3 coordDx, vec3 coordDy)
{
	float det = coordDx.x * coordDy.y - coordDx.y * coordDy.x;
	if (abs(det) <= 0.001 * length(coordDx.xy) * length(coordDy.xy))
		return vec2(0.0);
	
	return vec2(coordDy.y * coordDx.z - coordDx.y * coordDy.z, coordDx.x * coordDy.z - coordDy.x * coordDx.z) / det;
}

void main()
{
	// Shadow map coordinates and their depth slope, before any discard or branch so every
	// pixel of the quad takes part in the derivatives. Where the quad spans two faces of the
	// atlas the coordinates jump, so the slope is left out there
	vec2 bufferMin;
	vec2 fragCoord = pointShadowCoord(bufferMin);
	vec3 coordDepth = vec3(fragCoord, distance(vPosition, uShadowPosition));
	vec2 planeSlope = receiverPlaneSlope(dFdx(coordDepth), dFdy(coordDepth));
	if (fwidth(bufferMin.x) + fwidth(bufferMin.y) > 0.0)
		planeSlope = vec2(0.0);
	
    if (uMirrorClipEnabled > 0 && uIsSky < 1 && dot(vec4(vPosition, 1.0), uMirrorClipPlane) < 0.0)
        discard;

    vec3 light, spec = vec3(0.0);
    vec2 tex = vTexCoord;
    vec4 baseColor = texture2D(uTexture, tex) * vColor;
    
    // Alpha hashing
    if (uAlphaHash > 0) {
        if (baseColor.a < hash(vec2(hash(vPosition.xy + (uSampleIndex / 255.0)), vPosition.z + (uSampleIndex / 255.0))))
            discard;
        else
            baseColor.a = 1.0;
    }
    
    if (uIsSky > 0) {
        light = vec3(0.0);
        spec = vec3(uLightSpecular);
    } else {
        // Get material properties
        float roughness, metallic, emissive, F0, sss;
        getMaterial(roughness, metallic, emissive, F0, sss);
        vec3 normal = getMappedNormal(vTexCoord);
        
        float shadow = 1.0;
        float att = 0.0;
        vec3 subsurf = vec3(0.0);
        vec3 subsurfHighlight = vec3(0.0);
        float sssEntry = 1.0;
        
        // Diffuse factor
        float dif = max(0.0, dot(normal, normalize(uLightPosition - vPosition))); 
        
        // Improved attenuation with smooth transitions
        float fadeStart = uLightFar * (1.0 - uLightFadeSize);
        float fadeEnd = uLightFar;
        float dist = distance(vPosition, uLightPosition);
        att = 1.0 - smoothstep(fadeStart, fadeEnd, dist);
        att *= smoothstep(0.0, uLightNear * 2.0, dist);
        dif *= att;
        
        if (dif > 0.0 || sss > 0.0) {
            // Calculate bias and shadow
            float cosTheta = clamp(dot(normal, normalize(uLightPosition - vPosition)), 0.0, 1.0);
			float bias = (mix(3.6, 0.1, cosTheta) + (uLightSize * 100.0)) * uBias + (dist / 356.0);

            float fragDepth = distance(vPosition, uShadowPosition);
            
            if (uSSSClosed > 0 && sss > 0.001)
                sssEntry = sssClosedEntry(fragCoord, bufferMin, fragDepth, bias * 0.1, bias, max(uSSSRadius.r, max(uSSSRadius.g, uSSSRadius.b)) * sss);
            
            shadow = calculateShadow(fragCoord, bufferMin, fragDepth, planeSlope, bias, att, subsurf, subsurfHighlight, sss);
            
            // Fallback SSS for non-final or small light size
            if (uSSSLegacy < 1 && ((!uSSSHighQuality && sss > 0.001) || (uLightSize <= 0.0001 && sss > 0.001))) {
                vec3 rad, dis, falloff;
                
                // Main SSS
                if (uSSSStrength > 0.01) {
                    float sampleDepth = uLightNear + (uLightFar - uLightNear) * unpackDepth(getFilteredDepth(fragCoord, bufferMin));
                    rad = uSSSRadius * sss;
                    dis = vec3((fragDepth + bias) - sampleDepth) / 
                         (mix(uLightColor.rgb, vec3(1.0), uSSSColorThreshold) * uLightStrength * rad);
                    
                    if (fragDepth - (bias * 0.1) <= sampleDepth)
                        dis = vec3(0.0);
                    
                    falloff = pow(max(1.0 - pow(dis / rad, vec3(uSSSSharpness)), 0.0), 
                             vec3(uSSSSharpness * 0.5));
                    subsurf = (falloff / (pow(dis, vec3(2.0)) + 1.0) * att) * uSSSStrength;
                }
                
                // Highlight SSS
                if (uSSSHighlightStrength > 0.01) {
                    float sampleDepth = uLightNear + (uLightFar - uLightNear) * unpackDepth(getFilteredDepth(fragCoord, bufferMin));
                    rad = uSSSRadius * sss * (1.0 - uSSSHighlight);
                    dis = vec3((fragDepth + bias) - sampleDepth) / 
                         (mix(uLightColor.rgb, vec3(1.0), uSSSHighlightColorThreshold) * uLightStrength * rad);
                    
                    if (fragDepth - (bias * 0.1) <= sampleDepth)
                        dis = vec3(0.0);
                    
                    falloff = pow(max(1.0 - pow(dis / rad, vec3(uSSSHighlightSharpness)), 0.0), 
                             vec3(uSSSHighlightSharpness * 0.5));
                    subsurfHighlight += (falloff / (pow(dis, vec3(2.0)) + 1.0) * att) * uSSSHighlightStrength;
                }
            }

            // Legacy SSS
            if (uSSSLegacy > 0 && !uIgnore && sss > 0.0 && dif == 0.0) {
                float sampleDepth = uLightNear + (uLightFar - uLightNear) * unpackDepth(getFilteredDepth(fragCoord, bufferMin));
                subsurf = legacySSS(fragDepth, sampleDepth, 1.0, sss, att);
            }
        }
        
        // Final lighting calculations
        light = uLightColor.rgb * uLightStrength * dif * shadow;
        
        // Subsurface scattering contribution
        if (sss > 0.001) {
            subsurf *= sssEntry;
            subsurfHighlight *= sssEntry;
            float transDif = max(0.0, dot(normalize(-normal), normalize(uLightPosition - vPosition)));

            if (uSSSLegacy > 0)
            {
                // Highlight is the same lobe rescaled by the phase function
                subsurf *= 1.0 + uSSSHighlightStrength * legacyHighlightPhase(dot(normalize(vPosition - uCameraPosition), normalize(uLightPosition - vPosition)));
                light += uLightColor.rgb * uLightStrength * uSSSColor.rgb * transDif * subsurf;
                light *= mix(vec3(1.0), uSSSColor.rgb, clamp(sss, 0.0, 1.0));
            }
            else
            {
            float absorption = CSPhase(dot(normalize(vPosition - uCameraPosition), 
                                     normalize(uLightPosition - vPosition)), uAbsorption);
            
            subsurf *= absorption;
            subsurfHighlight *= absorption;
            
            // Mix both subsurface layers
            light += (mix(uLightColor.rgb, vec3(1.0), uSSSDesaturation) * uLightStrength * 
                     uSSSColor.rgb * transDif * subsurf) * smoothstep(0.0, 0.05, (sss / 50.0));
            light += (mix(uLightColor.rgb, vec3(1.0), uSSSHighlightDesaturation) * uLightStrength * 
                     uSSSColor.rgb * transDif * subsurfHighlight) * smoothstep(0.0, 0.05, (sss / 50.0));
            
            light *= mix(vec3(1.0), uSSSColor.rgb, clamp(sss / 75.0, 0.0, 1.0));
            }
        }
        
        // Specular highlights
        if (uLightSpecular * dif * shadow > 0.0)
		{
            vec3 N = normal;
            vec3 V = normalize(uCameraPosition - vPosition);
            vec3 L = normalize(uLightPosition - vPosition);
            vec3 H = normalize(V + L);
			
			// Increase roughness based on light size
			float lightDist = length(uLightPosition - vPosition);
			float sizeFactor = uLightSize / (lightDist + 0.001) * 1000.0;
			float adjustedRoughness = clamp(roughness + sizeFactor * 0.5, 0.0, 1.0);

			// Recompute the GGX terms with adjusted roughness
			float NDF = distributionGGX(N, H, adjustedRoughness);
			float G = geometrySmith(N, V, L, adjustedRoughness);
			float F = fresnelSchlickRoughness(max(dot(H, V), 0.0), F0, adjustedRoughness);

			float numerator = NDF * G * F;
			float denominator = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001;
			float specular = numerator / denominator;

			// Scale brightness slightly (large lights spread energy wider)
			float sizeAtten = 1.0 / (1.0 + uLightSize * 4.0);

			spec = uLightColor.rgb * shadow * uLightSpecular * dif *
			       (specular * sizeAtten * mix(vec3(1.0), baseColor.rgb, metallic));
        }
    }
    
    // Output
    gl_FragData[0] = vec4(light, baseColor.a);
    gl_FragData[1] = vec4(spec, baseColor.a);
    
    if (baseColor.a == 0.0)
        discard;
}
