uniform sampler2D uFogBuffer;
uniform vec4 uFogColor;
uniform float uGamma;

varying vec2 vTexCoord;

void main()
{
	float fog = texture2D(uFogBuffer, vTexCoord).r;
	// Fog is blended into the scene-linear buffer, so linearize its color like the sky's.
	// After tonemapping, fully fogged surfaces then match the sky fog behind them.
	gl_FragColor = vec4(pow(uFogColor.rgb, vec3(uGamma)), fog);
}
