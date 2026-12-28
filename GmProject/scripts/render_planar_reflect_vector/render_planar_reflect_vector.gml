/// @arg vec
/// @arg plane_normal

function render_planar_reflect_vector(v, norm)
{
	var d = 2 * (v[X] * norm[X] + v[Y] * norm[Y] + v[Z] * norm[Z]);
	return vec3(v[X] - d * norm[X], v[Y] - d * norm[Y], v[Z] - d * norm[Z])
}
