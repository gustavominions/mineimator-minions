function action_tl_frame_cam_fx_outline_radius(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_outline_radius, true)
	tl_value_set(e_value.CAM_FX_OUTLINE_RADIUS, value, add)
	tl_value_set_done()
}
