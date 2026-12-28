/// @arg value
/// @arg step
function view_transform_snap_value(val, step)
{
	if (step <= 0)
		return val
	return round(val / step) * step
}
