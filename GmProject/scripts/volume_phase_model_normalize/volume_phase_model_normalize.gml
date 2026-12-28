/// @arg val

function volume_phase_model_normalize(val)
{
	return clamp(round(val), 0, 1)
}
