function action_tl_frame_smoke_emit(enable)
{
	with (obj_timeline)
		if (selected)
			smoke_sim_emit = enable
}
