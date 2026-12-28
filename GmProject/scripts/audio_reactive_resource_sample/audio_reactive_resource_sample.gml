/// @arg res
/// @arg time_sec
/// @arg mode
/// @arg freq_min
/// @arg freq_max

function audio_reactive_resource_sample(res, time_sec, mode, freq_min, freq_max)
{
	if (res = null || !instance_exists(res) || !res.ready || res.sound_index = null)
		return 0
	return audio_reactive_sample(res.sound_index, time_sec, mode, freq_min, freq_max)
}
