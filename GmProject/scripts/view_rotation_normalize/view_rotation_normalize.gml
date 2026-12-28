/// @arg angle
function view_rotation_normalize(ang)
{
	while (ang > 180) ang -= 360
	while (ang < -180) ang += 360
	return ang
}
