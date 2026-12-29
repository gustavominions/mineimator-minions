varying vec2 vTexCoord;

uniform float uGradeWarmth;
uniform int uGradeCamera;

#pragma shady: inline(common_effect.EFFECT_COLOR_CORRECTION_LIB)

void main()
{
	vec4 color = texture2D(gm_BaseTexture, vTexCoord);
	if (uGradeWarmth != 0.0 && color.a > 0.0)
	{
		float warmth = uGradeWarmth * 0.25;
		vec3 gain = vec3(1.0 + warmth, 1.0, 1.0 - warmth);
		color.rgb = clamp((color.rgb / color.a) * gain, vec3(0.0), vec3(1.0)) * color.a;
	}
	if (uGradeCamera != 0)
		color = applyColorCorrection(color);
	gl_FragColor = color;
}
