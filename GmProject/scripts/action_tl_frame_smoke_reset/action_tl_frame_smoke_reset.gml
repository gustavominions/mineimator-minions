function action_tl_frame_smoke_reset()
{
	with (obj_timeline)
		if (selected && smoke_sim_enabled)
		{
			smoke_sim_baked = false
			smoke_simulation_reset(id, smoke_sim_resolution, smoke_sim_resolution, smoke_sim_resolution)
		}
}
