/// @arg tl
function bend_ik_rest_direction(tl)
{
	if (tl = null || !instance_exists(tl))
		return vec3(0, 0, -1)
	return vec3_normalize(vec3(tl.matrix_render[8], tl.matrix_render[9], tl.matrix_render[10]))
}
