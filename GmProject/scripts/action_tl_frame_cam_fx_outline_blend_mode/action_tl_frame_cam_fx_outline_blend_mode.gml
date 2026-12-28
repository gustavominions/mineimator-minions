function action_tl_frame_cam_fx_outline_blend_mode(mode)
{
	tl_value_set_start(action_tl_frame_cam_fx_outline_blend_mode, false)
	tl_value_set(e_value.CAM_FX_OUTLINE_BLEND_MODE, mode, false)
	tl_value_set_done()
}
