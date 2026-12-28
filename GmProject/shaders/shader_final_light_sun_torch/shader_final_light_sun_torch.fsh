#define PI 3.14159265
#define NUM_CASCADES 3
#define GOLDEN_ANGLE 2.399963

uniform int uIsSky;
uniform int uMirrorClipEnabled;
uniform vec4 uMirrorClipPlane;

uniform sampler2D uTexture; // static
uniform float uSampleIndex;
uniform int uAlphaHash;

uniform vec3 uLightDirection; // static
uniform vec4 uLightColor; // static
uniform float uLightStrength; // static
uniform float uSunNear[NUM_CASCADES]; // static
uniform float uSunFar[NUM_CASCADES]; // static
uniform vec2 uKernel2D;

uniform sampler2D uDepthBuffer0; // static
uniform sampler2D uDepthBuffer1; // static
uniform sampler2D uDepthBuffer2; // static
uniform float uCascadeEndClipSpace[NUM_CASCADES]; // static
uniform float uDepthBufferSize; // static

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
uniform float uLightSpecular;
uniform float uLightSize;
uniform float uShadowBlurSample;
uniform float uBias;

uniform float uDefaultSubsurface;
uniform float uDefaultEmissive;
uniform int uMaterialFormat;

uniform vec3 uCameraPosition; // static
uniform float uRoughness;
uniform float uMetallic;
uniform float uEmissive;
uniform float uNormalStrength;

uniform sampler2D uTextureMaterial; // static
uniform sampler2D uTextureNormal; // static
uniform int uUseNormalMap; // static

varying vec3 vPosition;
varying float vDepth;
varying vec3 vNormal;
varying vec3 vTangent;
varying mat3 vTBN;
varying vec2 vTexCoord;
varying vec4 vScreenCoord0;
varying vec4 vScreenCoord1;
varying vec4 vScreenCoord2;
varying vec4 vCustom;
varying float vClipSpaceDepth;
varying vec4 vColor;

float fresnelSchlickRoughness(float cosTheta, float F0, float roughness)
{
    return F0 + (max((1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float distributionGGX(vec3 N, vec3 H, float roughness)
{
    float a2 = roughness * roughness;
    a2 *= a2;
    float NdotH = max(dot(N, H), 0.0);
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * denom * denom);
}

float geometrySchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness)
{
    return geometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
           geometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

float unpackDepth(vec4 enc)
{
    return dot(enc, vec4(
        1.0,
        1.0/255.0,
        1.0/65025.0,
        1.0/16581375.0
    ));
}

vec4 cascadeDepthBuffer(int index, vec2 coord)
{
    if (index == 0)
        return texture2D(uDepthBuffer0, coord);
    else if (index == 1)
        return texture2D(uDepthBuffer1, coord);
    else
        return texture2D(uDepthBuffer2, coord);
}

vec4 cascadeScreenCoord(int index)
{
    if (index == 0)
        return vScreenCoord0;
    else if (index == 1)
        return vScreenCoord1;
    else
        return vScreenCoord2;
}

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

float hash(vec2 c)
{
	return fract(10000.0 * sin(17.0 * c.x + 0.1 * c.y) *
	(0.1 + abs(sin(13.0 * c.y + c.x))));
}

void getMaterial(out float roughness, out float metallic, out float emissive, out float F0, out float sss)
{
    vec4 matColor = texture2D(uTextureMaterial, vTexCoord);
    
    if (uMaterialFormat == 2) { // LabPBR
        if (matColor.g > 0.898) { // Metallic
            metallic = 1.0; F0 = 1.0; sss = 0.0;
        } else { // Non-metallic
            metallic = 0.0; F0 = matColor.g;
            sss = (matColor.b > 0.255) ? ((matColor.b - 0.255) * 1.34228) * max(uSSS, uDefaultSubsurface) : 0.0;
        }
        roughness = (1.0 - matColor.r) * (1.0 - matColor.r);
        emissive = (matColor.a < 1.0) ? matColor.a * 1.00392 * uDefaultEmissive : 0.0;
        return;
    }
    
    if (uMaterialFormat == 1) { // SEUS
        roughness = 1.0 - matColor.r;
        metallic = matColor.g;
        emissive = matColor.b * uDefaultEmissive;
    } else { // No map
        roughness = uRoughness;
        metallic = uMetallic;
        emissive = max(uEmissive, vCustom.z * uDefaultEmissive);
    }
    
    F0 = mix(0.0, 1.0, metallic);
    sss = max(uSSS, vCustom.w * uDefaultSubsurface);
}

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

// 0 when shadow map depths show light reaching this pixel's inner side. Without backfaces the 4
// neighbouring texels must agree, which keeps the glow on outlines, where one texel spills past the
// object. With backfaces the inner wall is in the map and neighbours on it can sit slightly in front
float sssClosedEntry(int cascadeIndex, vec2 coord, float fragDepth, float zeroThickness, float bias, float radius)
{
    float hole = sssThroughHole(fragDepth, mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], unpackDepth(cascadeDepthBuffer(cascadeIndex, coord))), zeroThickness, bias);
    if (uSSSClosed == 2 || hole < 0.5)
        return 1.0 - hole;

    float texel = 1.0 / uDepthBufferSize;
    hole *= sssNeighbourHole(fragDepth, mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], unpackDepth(cascadeDepthBuffer(cascadeIndex, coord + vec2(texel, 0.0)))), zeroThickness, bias, radius);
    hole *= sssNeighbourHole(fragDepth, mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], unpackDepth(cascadeDepthBuffer(cascadeIndex, coord - vec2(texel, 0.0)))), zeroThickness, bias, radius);
    hole *= sssNeighbourHole(fragDepth, mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], unpackDepth(cascadeDepthBuffer(cascadeIndex, coord + vec2(0.0, texel)))), zeroThickness, bias, radius);
    hole *= sssNeighbourHole(fragDepth, mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], unpackDepth(cascadeDepthBuffer(cascadeIndex, coord - vec2(0.0, texel)))), zeroThickness, bias, radius);
    return 1.0 - hole;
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
	// Derivatives before any discard or branch, so every pixel of the quad takes part
	vec3 coordDx0 = dFdx(vScreenCoord0.xyz);
	vec3 coordDy0 = dFdy(vScreenCoord0.xyz);
	vec3 coordDx1 = dFdx(vScreenCoord1.xyz);
	vec3 coordDy1 = dFdy(vScreenCoord1.xyz);
	vec3 coordDx2 = dFdx(vScreenCoord2.xyz);
	vec3 coordDy2 = dFdy(vScreenCoord2.xyz);
	
    if (uMirrorClipEnabled > 0 && uIsSky < 1 && dot(vec4(vPosition, 1.0), uMirrorClipPlane) < 0.0)
        discard;

    vec2 tex = vTexCoord;
    vec4 baseColor = texture2D(uTexture, tex) * vColor;
    
    // Early alpha test
    if (uAlphaHash > 0) {
        float h = hash(vec2(hash(vPosition.xy + (uSampleIndex / 255.0)), vPosition.z + (uSampleIndex / 255.0)));
        if (baseColor.a < h) discard;
        baseColor.a = 1.0;
    }

    // Fully transparent pixels are discarded
    if (baseColor.a == 0.0)
        discard;
		
    vec3 light = vec3(0.0);
    vec3 spec = vec3(0.0);
    float shadow = 1.0;
    vec3 subsurf = vec3(0.0);
    vec3 subsurfHighlight = vec3(0.0);
    float sssEntry = 1.0;

    if (uIsSky > 0) {
        // Sky pixels just get specular fallback
        spec = vec3(uLightSpecular);
	} else {
		
	    // Get material data
	    float roughness, metallic, emissive, F0, sss;
	    getMaterial(roughness, metallic, emissive, F0, sss);
    
	    vec3 normal = getMappedNormal(tex);
	    float dif = max(dot(normal, uLightDirection), 0.0);
    
	    if (dif > 0.0 || sss > 0.0)
		{
	        // Find cascade using binary search pattern
	        int cascadeIndex = 0;
	        if (vClipSpaceDepth < uCascadeEndClipSpace[1]) {
	            if (vClipSpaceDepth < uCascadeEndClipSpace[0]) {
	                cascadeIndex = 0;
	            } else {
	                cascadeIndex = 1;
	            }
	        } else {
	            cascadeIndex = 2;
	        }
        
	        vec4 screenCoord = cascadeScreenCoord(cascadeIndex);
	        float fragDepth = screenCoord.z;
	        vec2 fragCoord = screenCoord.xy;
        
	        if (fragCoord.x >= 0.0 && fragCoord.y >= 0.0 && fragCoord.x <= 1.0 && fragCoord.y <= 1.0) {
	            fragDepth = mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], fragDepth);
	            float bias = (mix(3.6, 0.1, dot(normal, uLightDirection)) + (uLightSize * 10.0)) * uBias;
	            
	            if (uSSSClosed > 0 && sss > 0.0)
	                sssEntry = sssClosedEntry(cascadeIndex, fragCoord, fragDepth, bias * 0.1, bias, max(uSSSRadius.r, max(uSSSRadius.g, uSSSRadius.b)) * sss);

	            if (uLightSize > 0.005)
				{
	                float blurAmount = uLightSize * (0.01 + (float(cascadeIndex) * -0.004)) * uKernel2D[1];
	                bias += (float(cascadeIndex) * (float(cascadeIndex) / 1.2) * 1.5);
					shadow = 0.0;
					
					// The samples spread over the rasterised triangle, which is tilted towards the
					// light by its own (flat) slope. Samples towards the light read the triangle
					// itself closer than this pixel, so a tilted triangle shadows part of itself,
					// and with smooth normals that self-shadow steps once per facet. Each sample is
					// compared against the triangle's plane instead, only where the plane is closer
					// to the light, so no shadow is added and occluders in front of the plane stay
					vec2 planeSlope;
					if (cascadeIndex == 0)
						planeSlope = receiverPlaneSlope(coordDx0, coordDy0);
					else if (cascadeIndex == 1)
						planeSlope = receiverPlaneSlope(coordDx1, coordDy1);
					else
						planeSlope = receiverPlaneSlope(coordDx2, coordDy2);
					planeSlope *= uSunFar[cascadeIndex] - uSunNear[cascadeIndex];
					float goldenAngle = 2.399963;
                
	                for (int i = 0; i < 128; i++)
					{
						if (i > int(uShadowBlurSample))
							break;
						// Golden Sampling
						float r = sqrt(float(i)+0.5) / sqrt(float(uShadowBlurSample));
						float theta = float(i) * GOLDEN_ANGLE + uKernel2D[0];

						vec2 sampleOffset = vec2(cos(theta), sin(theta)) * r * blurAmount;
	                    vec2 sampleCoord = fragCoord + sampleOffset;
                    
	                    if (sampleCoord.x >= 0.0 && sampleCoord.y >= 0.0 && sampleCoord.x <= 1.0 && sampleCoord.y <= 1.0) {
	                        float sampleDepth = mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], 
	                                             unpackDepth(cascadeDepthBuffer(cascadeIndex, sampleCoord)));
                        
	                        // Shadow calculation
	                        shadow += (fragDepth + min(dot(planeSlope, sampleOffset), 0.0) - bias) > sampleDepth ? 0.0 : 1.0;
                        
	                        // Subsurface scattering
	                        if (uSSSLegacy < 1 && uSSSHighQuality && sss > 0.0) {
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
	                                subsurf += (falloff / (pow(dis, vec3(2.0)) + 1.0)) * uSSSStrength;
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
	                                subsurfHighlight += (falloff / (pow(dis, vec3(2.0)) + 1.0)) * uSSSHighlightStrength;
	                            }
	                        }
	                    }
	                }
                
	                shadow /= uShadowBlurSample;
	                if (uSSSLegacy < 1 && uSSSHighQuality && sss > 0.0) {
	                    subsurf /= uShadowBlurSample;
	                    subsurfHighlight /= uShadowBlurSample;
	                }
	            } else {
	                float sampleDepth = mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], 
	                                     unpackDepth(cascadeDepthBuffer(cascadeIndex, fragCoord)));
	                shadow = (fragDepth - bias) > sampleDepth ? 0.0 : 1.0;
                
	                // Non-final SSS
	                if (uSSSLegacy < 1 && sss > 0.0) {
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
	                        subsurf = (falloff / (pow(dis, vec3(2.0)) + 1.0)) * uSSSStrength;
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
	                        subsurfHighlight = (falloff / (pow(dis, vec3(2.0)) + 1.0)) * uSSSHighlightStrength;
	                    }
	                }
	            }
			
				// Non-final SSS
	            if (uSSSLegacy < 1 && sss > 0.0 && !uSSSHighQuality) {
	                vec3 rad, dis, falloff;
	                float sampleDepth = mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex], 
	                                     unpackDepth(cascadeDepthBuffer(cascadeIndex, fragCoord)));
                    
	                // Main SSS
	                if (uSSSStrength > 0.01) {
	                    rad = uSSSRadius * sss;
	                    dis = vec3((fragDepth + bias) - sampleDepth) / 
	                            (mix(uLightColor.rgb, vec3(1.0), uSSSColorThreshold) * uLightStrength * rad);
                        
	                    if (fragDepth - (bias * 0.1) <= sampleDepth)
	                        dis = vec3(0.0);
                        
	                    falloff = pow(max(1.0 - pow(dis / rad, vec3(uSSSSharpness)), 0.0), 
	                                vec3(uSSSSharpness * 0.5));
	                    subsurf = (falloff / (pow(dis, vec3(2.0)) + 1.0)) * uSSSStrength;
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
	                    subsurfHighlight = (falloff / (pow(dis, vec3(2.0)) + 1.0)) * uSSSHighlightStrength;
	                }
	            }

	            // Legacy SSS
	            if (uSSSLegacy > 0 && sss > 0.0 && dif == 0.0) {
	                float sssBias = 1.0 + (float(cascadeIndex) * 2.0);
	                float sampleDepth = mix(uSunNear[cascadeIndex], uSunFar[cascadeIndex],
	                                     unpackDepth(cascadeDepthBuffer(cascadeIndex, fragCoord)));
	                subsurf = legacySSS(fragDepth, sampleDepth, sssBias, sss, 1.0);
	            }
	        }
	    }
    
	    // Diffuse light
	    light = uLightColor.rgb * (uLightStrength * dif * shadow);
    
	    // Subsurface scattering
	    if (sss > 0.0)
		{
	        subsurf *= sssEntry;
	        subsurfHighlight *= sssEntry;
	        float transDif = max(0.0, dot(normalize(-normal), uLightDirection));

	        if (uSSSLegacy > 0)
	        {
	            // Highlight is the same lobe rescaled by the phase function
	            subsurf *= 1.0 + uSSSHighlightStrength * legacyHighlightPhase(dot(normalize(vPosition - uCameraPosition), uLightDirection));
	            light += uLightColor.rgb * uLightStrength * uSSSColor.rgb * transDif * subsurf;
	            light *= mix(vec3(1.0), uSSSColor.rgb, clamp(sss, 0.0, 1.0));
	        }
	        else
	        {
	        float absorption = CSPhase(dot(normalize(vPosition - uCameraPosition), uLightDirection), uAbsorption);
        
	        subsurf *= absorption;
	        subsurfHighlight *= absorption;
        
	        // Mix both subsurface layers
	        light += (mix(uLightColor.rgb, vec3(1.0), uSSSDesaturation) * uLightStrength * uSSSColor.rgb * transDif * subsurf) * smoothstep(0.0, 0.05, (sss / 50.0));
	        light += (mix(uLightColor.rgb, vec3(1.0), uSSSHighlightDesaturation) * uLightStrength * uSSSColor.rgb * transDif * subsurfHighlight) * smoothstep(0.0, 0.05, (sss / 50.0));
        
	        light *= mix(vec3(1.0), uSSSColor.rgb, clamp(sss / 75.0, 0.0, 1.0));
	        }
	    }
    
	    // Specular highlights
	    if (uLightSpecular * dif * shadow > 0.0)
		{
	        vec3 V = normalize(uCameraPosition - vPosition);
	        vec3 H = normalize(V + uLightDirection);
	        float NDF = distributionGGX(normal, H, roughness);
	        float G = geometrySmith(normal, V, uLightDirection, roughness);
	        float F = fresnelSchlickRoughness(max(dot(H, V), 0.0), F0, roughness);
        
	        float denominator = 4.0 * max(dot(normal, V), 0.0) * max(dot(normal, uLightDirection), 0.0) + 0.0001;
	        spec = uLightColor.rgb * (uLightSpecular * dif * shadow) * (NDF * G * F / denominator) * mix(vec3(1.0), baseColor.rgb, metallic);
	    }
	}
    
    // Final output
    gl_FragData[0] = vec4(light, baseColor.a);
    gl_FragData[1] = vec4(spec, baseColor.a);
}
