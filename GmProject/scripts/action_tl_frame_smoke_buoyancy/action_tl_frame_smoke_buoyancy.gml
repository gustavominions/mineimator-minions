function action_tl_frame_smoke_buoyancy(value, add)
{
	var v = value / 100;
	with (obj_timeline)
		if (selected)
			smoke_sim_buoyancy = clamp(smoke_sim_buoyancy * add + v, -2, 5)
}
