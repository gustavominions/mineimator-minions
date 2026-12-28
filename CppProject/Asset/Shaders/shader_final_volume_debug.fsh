/// shader_final_volume_debug

varying vec2 vTexCoord;

uniform sampler2D uVolumeBuffer;
uniform sampler2D uVolumeExtinctionBuffer;
uniform float uDebugMode;

void main()
{
	vec4 volume = texture2D(uVolumeBuffer, vTexCoord);
	vec4 extinction = texture2D(uVolumeExtinctionBuffer, vTexCoord);
	vec3 color = volume.rgb;

	if (uDebugMode < 0.5)
		color = vec3(1.0 - exp(-volume.a));
	else if (uDebugMode < 1.5)
		color = volume.rgb;
	else if (uDebugMode < 2.5)
		color = exp(-max(extinction.rgb, vec3(0.0)));

	gl_FragColor = vec4(color, 1.0);
}
