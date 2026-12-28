/// @arg basesurface

function render_fx_outline(prevsurf)
{
	var resultsurf = render_high_get_apply_surface();
	
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		
		render_shader_obj = shader_map[?shader_final_outline]
		with (render_shader_obj)
		{
			shader_use()
			if (surface_exists(render_surface_depth))
			{
				texture_set_stage(sampler_handle[e_sampler.DEPTH_BUFFER], surface_get_texture(render_surface_depth))
				gpu_set_texfilter_ext(sampler_handle[e_sampler.DEPTH_BUFFER], false)
			}
			if (surface_exists(render_surface_normal))
			{
				texture_set_stage(sampler_handle[e_sampler.NORMAL_BUFFER], surface_get_texture(render_surface_normal))
				gpu_set_texfilter_ext(sampler_handle[e_sampler.NORMAL_BUFFER], false)
			}
			if (surface_exists(render_surface_glow))
			{
				texture_set_stage(sampler_handle[e_sampler.EMISSIVE_BUFFER], surface_get_texture(render_surface_glow))
				gpu_set_texfilter_ext(sampler_handle[e_sampler.EMISSIVE_BUFFER], false)
			}
			render_set_uniform(e_uniform.NORMAL_BUFFER_SCALE, 1)
			render_set_uniform(e_uniform.NEAR, depth_near)
			render_set_uniform(e_uniform.FAR, depth_far)
			render_set_uniform(e_uniform.PROJ_MATRIX_INV, matrix_inverse_ext(proj_matrix))
			render_set_uniform(e_uniform.RADIUS, render_camera_effects[e_value.CAM_FX_OUTLINE_RADIUS])
			render_set_uniform(e_uniform.POWER, render_camera_effects[e_value.CAM_FX_OUTLINE_POWER])
			render_set_uniform(e_uniform.THRESHOLD_DEPTH, render_camera_effects[e_value.CAM_FX_OUTLINE_THRESHOLD_DEPTH])
			render_set_uniform(e_uniform.THRESHOLD_DEPTH_FADE, 0.05)
			render_set_uniform(e_uniform.THRESHOLD_NORMAL, render_camera_effects[e_value.CAM_FX_OUTLINE_THRESHOLD_NORMAL])
			render_set_uniform(e_uniform.THRESHOLD_NORMAL_FADE, 0.05)
			render_set_uniform_int(e_uniform.OUTLINE_NORMAL, render_camera_effects[e_value.CAM_FX_OUTLINE_NORMAL])
			render_set_uniform_color(e_uniform.COLOR, render_camera_effects[e_value.CAM_FX_OUTLINE_COLOR], 1)
			render_set_uniform_vec2(e_uniform.SCREEN_SIZE, render_width, render_height)
			render_set_uniform_int(e_uniform.BLEND_MODE, render_camera_effects[e_value.CAM_FX_OUTLINE_BLEND_MODE])
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
