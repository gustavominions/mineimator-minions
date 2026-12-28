function action_tl_frame_smoke_dissipation(value, add)
{
	var v = value / 100;
	with (obj_timeline)
		if (selected)
			smoke_sim_dissipation = clamp(smoke_sim_dissipation * add + v, 0.5, 1)
}
