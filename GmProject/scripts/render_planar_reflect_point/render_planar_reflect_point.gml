/// @arg point
/// @arg plane_origin
/// @arg plane_normal

function render_planar_reflect_point(pt, orig, norm)
{
	var dx = pt[X] - orig[X];
	var dy = pt[Y] - orig[Y];
	var dz = pt[Z] - orig[Z];
	var d = 2 * (dx * norm[X] + dy * norm[Y] + dz * norm[Z]);
	return point3D(pt[X] - d * norm[X], pt[Y] - d * norm[Y], pt[Z] - d * norm[Z])
}
