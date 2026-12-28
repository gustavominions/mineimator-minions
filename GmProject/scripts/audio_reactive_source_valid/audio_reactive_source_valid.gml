/// @arg source

function audio_reactive_source_valid(src)
{
	if (src = null || !instance_exists(src))
		return false
	if (src.object_index = obj_timeline)
		return (src.type = e_tl_type.AUDIO_TRACK)
	if (src.object_index = obj_resource)
		return (src.type = e_res_type.SOUND && src.ready && src.sound_index != null)
	return false
}
