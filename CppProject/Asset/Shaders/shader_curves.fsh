varying vec2 vTexCoord;

uniform sampler2D uCurvesLUT;
uniform vec3 uCurvesBlack;
uniform vec3 uCurvesWhite;

void main()
{
	vec4 col = texture2D(gm_BaseTexture, vTexCoord);

	vec3 range = uCurvesWhite - uCurvesBlack;
	col.rgb = clamp((col.rgb - uCurvesBlack) / max(range, vec3(0.0001)), vec3(0.0), vec3(1.0));

	col.r = texture2D(uCurvesLUT, vec2(col.r, 0.375)).r;
	col.g = texture2D(uCurvesLUT, vec2(col.g, 0.625)).r;
	col.b = texture2D(uCurvesLUT, vec2(col.b, 0.875)).r;
	gl_FragColor = vec4(col.rgb, col.a);
}