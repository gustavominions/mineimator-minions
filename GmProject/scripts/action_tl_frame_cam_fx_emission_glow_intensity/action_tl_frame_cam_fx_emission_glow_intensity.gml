function action_tl_frame_cam_fx_emission_glow_intensity(value, add)
{
	tl_value_set_start(action_tl_frame_cam_fx_emission_glow_intensity, true)
	tl_value_set(e_value.CAM_FX_EMISSION_GLOW_INTENSITY, value / 100, add)
	tl_value_set_done()
}
