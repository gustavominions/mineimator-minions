function action_tl_frame_cam_fx_outline_normal(enable)
{
	tl_value_set_start(action_tl_frame_cam_fx_outline_normal, false)
	tl_value_set(e_value.CAM_FX_OUTLINE_NORMAL, enable, false)
	tl_value_set_done()
}
