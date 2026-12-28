/// @arg val

function volume_scale_mode_normalize(val)
{
	return clamp(round(val), 0, 1)
}
