/// @arg basesurface
/// Vexel 2-pass HDR Gaussian emission glow using shader_final_hdr_blur + shader_final_hdr_add.

function render_fx_emission_glow(prevsurf)
{
	if (!surface_exists(render_surface_glow))
		return prevsurf
	
	var intensity = render_camera_effects[e_value.CAM_FX_EMISSION_GLOW_INTENSITY];
	if (intensity <= 0)
		return prevsurf
	
	render_surface[0] = surface_require(render_surface[0], render_width, render_height)
	render_surface[2] = surface_require(render_surface[2], render_width, render_height)
	var blur_h = render_surface[0];
	var blur_v = render_surface[2];
	var resultsurf = render_high_get_apply_surface();
	var samples = 9;
	var kernel = render_generate_gaussian_kernel(samples);
	var radius = 12 * (render_height / 720);
	
	gpu_set_texrepeat(false)
	
	// Horizontal HDR blur
	surface_set_target(blur_h)
	{
		draw_clear_alpha(c_black, 0)
		render_shader_obj = shader_map[?shader_final_hdr_blur]
		with (render_shader_obj)
		{
			shader_use()
			render_set_uniform_vec2(e_uniform.SCREEN_SIZE, render_width, render_height)
			render_set_uniform(e_uniform.RADIUS, radius)
			render_set_uniform_vec2(e_uniform.DIRECTION, 1, 0)
			render_set_uniform(e_uniform.KERNEL, kernel)
			render_set_uniform_int(e_uniform.SAMPLES, samples)
			render_set_uniform_int(e_uniform.USE_PACKED_HDR, 0)
			render_set_uniform(e_uniform.HDR_RANGE, 1)
		}
		draw_surface_exists(render_surface_glow, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	
	// Vertical HDR blur
	surface_set_target(blur_v)
	{
		draw_clear_alpha(c_black, 0)
		render_shader_obj = shader_map[?shader_final_hdr_blur]
		with (render_shader_obj)
		{
			shader_use()
			render_set_uniform_vec2(e_uniform.SCREEN_SIZE, render_width, render_height)
			render_set_uniform(e_uniform.RADIUS, radius)
			render_set_uniform_vec2(e_uniform.DIRECTION, 0, 1)
			render_set_uniform(e_uniform.KERNEL, kernel)
			render_set_uniform_int(e_uniform.SAMPLES, samples)
			render_set_uniform_int(e_uniform.USE_PACKED_HDR, 0)
			render_set_uniform(e_uniform.HDR_RANGE, 1)
		}
		draw_surface_exists(blur_h, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	
	// HDR add onto base surface
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		render_shader_obj = shader_map[?shader_final_hdr_add]
		with (render_shader_obj)
		{
			shader_use()
			texture_set_stage(sampler_handle[e_sampler.ADD_TEXTURE], surface_get_texture(blur_v))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.ADD_TEXTURE], true)
			render_set_uniform(e_uniform.AMOUNT, intensity)
			render_set_uniform_int(e_uniform.USE_PACKED_HDR, 0)
			render_set_uniform(e_uniform.HDR_RANGE, 1)
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
