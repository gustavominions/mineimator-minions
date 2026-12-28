function action_tl_frame_smoke_live_preview(enable)
{
	with (obj_timeline)
		if (selected)
			smoke_sim_live_preview = enable
}
