function volume_simulation_live_update(tl)
{
	if (tl = null || !instance_exists(tl) || !tl.smoke_sim_enabled)
		return 0
	var frame = max(0, round(app.timeline_marker));
	var cache_path = volume_simulation_bake_cache_path(tl, frame);
	if (tl.smoke_sim_baked && file_exists_lib(cache_path))
	{
		smoke_simulation_cache_load(tl.id, cache_path, frame)
		tl.smoke_sim_surface = smoke_simulation_upload_density(tl.id, tl.smoke_sim_surface)
		return 1
	}
	if (!tl.smoke_sim_live_preview)
		return 0
	smoke_simulation_frame_begin(tl.id, frame)
	var dt = 1 / max(1, app.project_tempo);
	var emit_val = (tl.smoke_sim_emit ? tl.smoke_sim_density : 0);
	smoke_simulation_frame_end(tl.id, dt, emit_val, tl.smoke_sim_buoyancy, tl.smoke_sim_dissipation)
	tl.smoke_sim_surface = smoke_simulation_upload_density(tl.id, tl.smoke_sim_surface)
	return 1
}
