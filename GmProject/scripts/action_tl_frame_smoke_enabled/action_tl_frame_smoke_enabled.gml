function action_tl_frame_smoke_enabled(enable)
{
	with (obj_timeline)
		if (selected)
		{
			smoke_sim_enabled = enable
			if (enable)
				smoke_simulation_reset(id, smoke_sim_resolution, smoke_sim_resolution, smoke_sim_resolution)
			else
				smoke_simulation_destroy(id)
		}
}
