/// @arg val

function volume_shape_normalize(val)
{
	return clamp(round(val), 0, 5)
}
