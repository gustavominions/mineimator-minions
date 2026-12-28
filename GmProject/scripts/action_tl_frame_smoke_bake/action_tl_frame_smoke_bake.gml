function action_tl_frame_smoke_bake()
{
	var total_frames = max(1, min(300, round(app.timeline_length)));
	var dt = 1 / max(1, app.project_tempo);
	with (obj_timeline)
	{
		if (selected && smoke_sim_enabled)
		{
			smoke_simulation_reset(id, smoke_sim_resolution, smoke_sim_resolution, smoke_sim_resolution)
			for (var f = 0; f <= total_frames; f++)
			{
				smoke_simulation_frame_begin(id, f)
				var emit_val = (smoke_sim_emit ? smoke_sim_density : 0);
				smoke_simulation_frame_end(id, dt, emit_val, smoke_sim_buoyancy, smoke_sim_dissipation)
				smoke_simulation_cache_save(id, volume_simulation_bake_cache_path(id, f), f)
			}
			smoke_sim_baked = true
		}
	}
}
