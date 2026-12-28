attribute vec3 in_Position;

uniform mat4 uCaptureViewProjection;
uniform mat4 uTAAMatrix;
uniform float uNear;
uniform float uFar;

varying vec4 vCapturePosition;
varying vec4 vMainPosition;
varying float vMainDepth;

void main()
{
	vec4 worldPosition = gm_Matrices[MATRIX_WORLD] * vec4(in_Position, 1.0);
	vec4 viewPosition = gm_Matrices[MATRIX_VIEW] * worldPosition;
	gl_Position = uTAAMatrix * gm_Matrices[MATRIX_PROJECTION] * viewPosition;
	vMainPosition = gl_Position;
	vCapturePosition = uCaptureViewProjection * worldPosition;
	vMainDepth = (viewPosition.z - uNear) / (uFar - uNear);
}
