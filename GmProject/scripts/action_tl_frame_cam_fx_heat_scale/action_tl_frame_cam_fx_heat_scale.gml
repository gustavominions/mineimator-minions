function action_tl_frame_cam_fx_heat_scale(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_heat_scale, true)
	tl_value_set(e_value.CAM_FX_HEAT_SCALE, value, add)
	tl_value_set_done()
}
