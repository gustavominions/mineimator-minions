function action_tl_frame_cam_fx_remove_background_enable(enable)
{
	tl_value_set_start(action_tl_frame_cam_fx_remove_background_enable, false)
	tl_value_set(e_value.CAM_FX_REMOVE_BACKGROUND_ENABLE, enable, false)
	tl_value_set_done()
}
