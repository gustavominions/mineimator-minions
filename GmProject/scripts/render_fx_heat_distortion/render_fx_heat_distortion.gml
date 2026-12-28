/// @arg basesurface

function render_fx_heat_distortion(prevsurf)
{
	var resultsurf = render_high_get_apply_surface();
	
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		
		render_shader_obj = shader_map[?shader_final_heat_distortion]
		with (render_shader_obj)
		{
			shader_use()
			render_set_uniform(e_uniform.TIME, (app.timeline_marker / max(1, app.project_tempo)) * render_camera_effects[e_value.CAM_FX_HEAT_SPEED])
			render_set_uniform(e_uniform.STRENGTH, render_camera_effects[e_value.CAM_FX_HEAT_STRENGTH])
			render_set_uniform(e_uniform.SCALE, render_camera_effects[e_value.CAM_FX_HEAT_SCALE])
			render_set_uniform_vec2(e_uniform.RESOLUTION, render_width, render_height)
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
