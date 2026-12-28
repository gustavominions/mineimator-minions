function action_tl_frame_cam_fx_smaa_power(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_smaa_power, true)
	tl_value_set(e_value.CAM_FX_SMAA_POWER, value / 100, add)
	tl_value_set_done()
}
