varying vec2 vTexCoord;

uniform float uGradeWarmth;
uniform int uGradeCamera;
uniform float uGradeLift;
uniform float uGradeGamma;
uniform float uGradeGain;
uniform vec4 uGradeLiftColor;
uniform vec4 uGradeGammaColor;
uniform vec4 uGradeGainColor;
uniform float uGradeContrast;
uniform float uGradePivot;

#pragma shady: inline(common_effect.EFFECT_COLOR_CORRECTION_LIB)

vec3 gradeChroma(vec3 color)
{
	return color - vec3((color.r + color.g + color.b) / 3.0);
}

bool gradeHasChroma(vec3 color)
{
	return color.r != color.g || color.r != color.b;
}

void main()
{
	vec4 color = texture2D(gm_BaseTexture, vTexCoord);
	if (uGradeWarmth != 0.0 && color.a > 0.0)
	{
		float warmth = uGradeWarmth * 0.25;
		vec3 gain = vec3(1.0 + warmth, 1.0, 1.0 - warmth);
		color.rgb = clamp((color.rgb / color.a) * gain, vec3(0.0), vec3(1.0)) * color.a;
	}
	if ((uGradeLift != 0.0 || uGradeGamma != 1.0 || uGradeGain != 1.0) && color.a > 0.0)
	{
		vec3 straight = color.rgb / color.a;
		vec3 lifted = max(vec3(0.0), straight + uGradeLift * (vec3(1.0) - straight));
		vec3 graded = pow(lifted, vec3(1.0 / uGradeGamma)) * uGradeGain;
		color.rgb = clamp(graded, vec3(0.0), vec3(1.0)) * color.a;
	}
	if ((gradeHasChroma(uGradeLiftColor.rgb) || gradeHasChroma(uGradeGammaColor.rgb) || gradeHasChroma(uGradeGainColor.rgb)) && color.a > 0.0)
	{
		vec3 straight = color.rgb / color.a;
		vec3 lift = gradeChroma(uGradeLiftColor.rgb) * 0.25;
		vec3 gamma = exp2(gradeChroma(uGradeGammaColor.rgb));
		vec3 gain = exp2(gradeChroma(uGradeGainColor.rgb));
		vec3 lifted = max(vec3(0.0), straight + lift * (vec3(1.0) - straight));
		color.rgb = clamp(pow(lifted, vec3(1.0) / gamma) * gain, vec3(0.0), vec3(1.0)) * color.a;
	}
	if (uGradeContrast != 1.0 && color.a > 0.0)
	{
		vec3 pivot = vec3(uGradePivot);
		vec3 graded = (color.rgb / color.a - pivot) * uGradeContrast + pivot;
		color.rgb = clamp(graded, vec3(0.0), vec3(1.0)) * color.a;
	}
	if (uGradeCamera != 0)
		color = applyColorCorrection(color);
	gl_FragColor = color;
}
