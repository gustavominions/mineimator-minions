/// shader_preview_gobo

attribute vec3 in_Position;
attribute vec4 in_Colour;
attribute vec2 in_TextureCoord;

uniform vec4 uBlendColor;
uniform vec2 uTextureOffset;
uniform mat4 uTAAMatrix;

varying vec3 vPosition;
varying vec2 vTexCoord;
varying vec4 vColor;

void main()
{
	vPosition = (gm_Matrices[MATRIX_WORLD] * vec4(in_Position, 1.0)).xyz;
	vTexCoord = in_TextureCoord + uTextureOffset;
	vColor = in_Colour * uBlendColor;
	gl_Position = uTAAMatrix * gm_Matrices[MATRIX_PROJECTION] * (gm_Matrices[MATRIX_VIEW] * vec4(vPosition, 1.0));
}
