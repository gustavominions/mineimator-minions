function action_tl_frame_cam_fx_outline_threshold_depth(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_outline_threshold_depth, true)
	tl_value_set(e_value.CAM_FX_OUTLINE_THRESHOLD_DEPTH, value / 100, add)
	tl_value_set_done()
}
