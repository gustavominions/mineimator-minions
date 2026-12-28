/// @arg basesurface

function render_fx_curves(prevsurf)
{
	var resultsurf = render_high_get_apply_surface();
	
	// Build identity 256x4 LUT once
	if (!surface_exists(render_surface_curves_lut))
	{
		render_surface_curves_lut = surface_create(256, 4)
		surface_set_target(render_surface_curves_lut)
		{
			draw_clear_alpha(c_black, 1)
			for (var i = 0; i < 256; i++)
			{
				var c = make_color_rgb(i, i, i);
				draw_box(i, 0, 1, 4, false, c, 1)
			}
		}
		surface_reset_target()
	}
	
	var cblack = render_camera_effects[e_value.CAM_FX_CURVES_BLACK];
	var cwhite = render_camera_effects[e_value.CAM_FX_CURVES_WHITE];
	
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		
		render_shader_obj = shader_map[?shader_curves]
		with (render_shader_obj)
		{
			shader_use()
			texture_set_stage(sampler_handle[e_sampler.CURVES_LUT], surface_get_texture(render_surface_curves_lut))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.CURVES_LUT], true)
			render_set_uniform_vec3(e_uniform.CURVES_BLACK, color_get_red(cblack) / 255, color_get_green(cblack) / 255, color_get_blue(cblack) / 255)
			render_set_uniform_vec3(e_uniform.CURVES_WHITE, color_get_red(cwhite) / 255, color_get_green(cwhite) / 255, color_get_blue(cwhite) / 255)
		}
		draw_surface_exists(prevsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
