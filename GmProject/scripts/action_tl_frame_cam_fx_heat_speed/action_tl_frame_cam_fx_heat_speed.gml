function action_tl_frame_cam_fx_heat_speed(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_heat_speed, true)
	tl_value_set(e_value.CAM_FX_HEAT_SPEED, value / 100, add)
	tl_value_set_done()
}
