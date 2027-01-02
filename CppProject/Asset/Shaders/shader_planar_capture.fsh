#pragma shady: inline(common_color_fog_lights.UNIFORMS)
uniform vec3 uPlanarClipNormal; // static
uniform vec3 uPlanarClipOrigin; // static

void main()
{
	if (dot(vPosition - uPlanarClipOrigin, uPlanarClipNormal) < 0.0)
		discard;
#pragma shady: inline(common_color_fog_lights.FRAGMENT)
}
