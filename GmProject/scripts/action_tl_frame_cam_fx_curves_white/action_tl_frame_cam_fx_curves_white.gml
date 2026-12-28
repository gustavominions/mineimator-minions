function action_tl_frame_cam_fx_curves_white(color)
{
	tl_value_set_start(action_tl_frame_cam_fx_curves_white, true)
	tl_value_set(e_value.CAM_FX_CURVES_WHITE, color, false)
	tl_value_set_done()
}
