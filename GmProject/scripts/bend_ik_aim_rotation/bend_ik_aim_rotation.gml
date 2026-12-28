/// @arg from_vec
/// @arg to_vec
function bend_ik_aim_rotation(from_v, to_v)
{
	var a = vec3_normalize(from_v);
	var b = vec3_normalize(to_v);
	var d = clamp(vec3_dot(a, b), -1, 1);
	return radtodeg(arccos(d))
}
