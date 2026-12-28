/// @arg tl
/// @arg target_pos
function bend_ik_target_rotation(tl, target_pos)
{
	if (tl = null || !instance_exists(tl))
		return 0
	var orig = point3D(tl.matrix_render[MAT_X], tl.matrix_render[MAT_Y], tl.matrix_render[MAT_Z]);
	var dir = vec3_sub(target_pos, orig);
	return bend_ik_aim_rotation(bend_ik_rest_direction(tl), dir)
}
