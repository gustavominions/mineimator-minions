/// @arg basesurface

function render_fx_smaa(prevsurf)
{
	var resultsurf = render_high_get_apply_surface();
	
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		
		render_shader_obj = shader_map[?shader_SMAA_Antialiasing]
		with (render_shader_obj)
		{
			shader_use()
			texture_set_stage(sampler_handle[e_sampler.SCREEN], surface_get_texture(prevsurf))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.SCREEN], true)
			render_set_uniform_vec2(e_uniform.RESOLUTION, render_width, render_height)
			render_set_uniform(e_uniform.POWER, render_camera_effects[e_value.CAM_FX_SMAA_POWER])
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
