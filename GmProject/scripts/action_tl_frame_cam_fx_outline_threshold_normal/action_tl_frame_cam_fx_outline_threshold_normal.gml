function action_tl_frame_cam_fx_outline_threshold_normal(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_outline_threshold_normal, true)
	tl_value_set(e_value.CAM_FX_OUTLINE_THRESHOLD_NORMAL, value / 100, add)
	tl_value_set_done()
}
