function action_tl_frame_cam_fx_curves_black(color)
{
	tl_value_set_start(action_tl_frame_cam_fx_curves_black, true)
	tl_value_set(e_value.CAM_FX_CURVES_BLACK, color, false)
	tl_value_set_done()
}
