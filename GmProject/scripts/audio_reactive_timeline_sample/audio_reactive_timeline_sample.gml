/// @arg tl
/// @arg marker
/// @arg mode
/// @arg freq_min
/// @arg freq_max

function audio_reactive_timeline_sample(tl, marker, mode, freq_min, freq_max)
{
	if (tl = null || !instance_exists(tl) || tl.type != e_tl_type.AUDIO_TRACK || tl.hide)
		return 0
	var tempo = max(1, app.project_tempo);
	var peak = 0;
	for (var i = 0; i < ds_list_size(tl.keyframe_list); i++)
	{
		var kf = tl.keyframe_list[|i];
		var res = kf.value[e_value.SOUND_OBJ];
		if (res = null || !instance_exists(res) || !res.ready || res.sound_index = null)
			continue
		var kf_start = kf.position;
		var kf_len = kf.value[e_value.SOUND_END] - kf.value[e_value.SOUND_START];
		if (kf_len <= 0)
			kf_len = (res.sound_samples / sample_rate) * tempo;
		if (marker >= kf_start && marker <= kf_start + kf_len)
		{
			var local_sec = ((marker - kf_start) / tempo) + (kf.value[e_value.SOUND_START] / tempo);
			var vol = kf.value[e_value.SOUND_VOLUME];
			var s = audio_reactive_resource_sample(res, local_sec, mode, freq_min, freq_max) * vol;
			peak = max(peak, s);
		}
	}
	return clamp(peak, 0, 1)
}
