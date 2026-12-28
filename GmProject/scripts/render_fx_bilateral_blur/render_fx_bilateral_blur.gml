/// @arg basesurface

function render_fx_bilateral_blur(prevsurf)
{
	if (!surface_exists(render_surface_depth) || !surface_exists(render_surface_normal))
		return prevsurf
	
	var resultsurf = render_high_get_apply_surface();
	
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		
		render_shader_obj = shader_map[?shader_bilateral_blur]
		with (render_shader_obj)
		{
			shader_use()
			texture_set_stage(sampler_handle[e_sampler.INDIRECT_TEX], surface_get_texture(prevsurf))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.INDIRECT_TEX], true)
			texture_set_stage(sampler_handle[e_sampler.DEPTH_BUFFER], surface_get_texture(render_surface_depth))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.DEPTH_BUFFER], false)
			texture_set_stage(sampler_handle[e_sampler.NORMAL_BUFFER], surface_get_texture(render_surface_normal))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.NORMAL_BUFFER], false)
			render_set_uniform_vec2(e_uniform.SCREEN_SIZE, render_width, render_height)
			render_set_uniform(e_uniform.DEPTH_SIGMA, render_camera_effects[e_value.CAM_FX_BILATERAL_DEPTH_SIGMA])
			render_set_uniform(e_uniform.NORMAL_SIGMA, render_camera_effects[e_value.CAM_FX_BILATERAL_NORMAL_SIGMA])
			render_set_uniform(e_uniform.BILATERAL_RADIUS, render_camera_effects[e_value.CAM_FX_BILATERAL_RADIUS])
			render_set_uniform(e_uniform.NORMAL_BUFFER_SCALE, 1)
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
