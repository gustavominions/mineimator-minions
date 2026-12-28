/// @arg value
/// @arg response_mode
/// @arg phase
/// @arg strength

function audio_reactive_response_sample(val, response_mode, phase, strength)
{
	var shaped = clamp(val, 0, 1) * strength;
	if (response_mode = "sway")
		return sin(phase) * shaped
	return shaped
}
