/// @arg basesurface

function render_fx_remove_background(prevsurf)
{
	if (!surface_exists(render_surface_mask))
		return prevsurf
	
	var resultsurf = render_high_get_apply_surface();
	
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		
		render_shader_obj = shader_map[?shader_remove_background]
		with (render_shader_obj)
		{
			shader_use()
			texture_set_stage(sampler_handle[e_sampler.PREV_SURFACE], surface_get_texture(prevsurf))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.PREV_SURFACE], false)
			texture_set_stage(sampler_handle[e_sampler.ALPHA_SURFACE], surface_get_texture(render_surface_mask))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.ALPHA_SURFACE], false)
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
