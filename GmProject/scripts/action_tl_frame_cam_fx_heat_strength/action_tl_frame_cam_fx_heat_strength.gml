function action_tl_frame_cam_fx_heat_strength(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_heat_strength, true)
	tl_value_set(e_value.CAM_FX_HEAT_STRENGTH, value / 1000, add)
	tl_value_set_done()
}
