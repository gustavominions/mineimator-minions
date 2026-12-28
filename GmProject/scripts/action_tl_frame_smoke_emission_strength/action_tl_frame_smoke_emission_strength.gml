function action_tl_frame_smoke_emission_strength(value, add)
{
	var v = value / 100;
	with (obj_timeline)
		if (selected)
			smoke_sim_emission_strength = clamp(smoke_sim_emission_strength * add + v, 0, 10)
}
