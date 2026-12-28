function action_tl_frame_cam_fx_bilateral_depth_sigma(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_bilateral_depth_sigma, true)
	tl_value_set(e_value.CAM_FX_BILATERAL_DEPTH_SIGMA, value / 100, add)
	tl_value_set_done()
}
