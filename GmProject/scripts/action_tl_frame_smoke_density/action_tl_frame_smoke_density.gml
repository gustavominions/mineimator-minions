function action_tl_frame_smoke_density(value, add)
{
	var v = value / 100;
	with (obj_timeline)
		if (selected)
			smoke_sim_density = clamp(smoke_sim_density * add + v, 0, 5)
}
