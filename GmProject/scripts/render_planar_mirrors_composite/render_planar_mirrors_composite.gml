/// @arg basesurface

function render_planar_mirrors_composite(finalsurf)
{
	var count = ds_list_size(render_planar_mirror_list);
	if (count <= 0 || render_planar_capturing)
		return finalsurf
	
	surface_set_target(finalsurf)
	{
		render_world_start(depth_far)
		gpu_set_ztestenable(true)
		gpu_set_zwriteenable(false)
		gpu_set_blendmode(bm_normal)
		
		render_shader_obj = shader_map[?shader_final_planar_mirror]
		for (var i = 0; i < count; i++)
		{
			var tl = render_planar_mirror_list[|i];
			if (!instance_exists(tl) || !surface_exists(tl.planar_mirror_capture) || tl.temp = null || tl.temp.shape_vbuffer = null)
				continue
			
			var capw = surface_get_width(tl.planar_mirror_capture);
			var caph = surface_get_height(tl.planar_mirror_capture);
			with (render_shader_obj)
			{
				shader_use()
				texture_set_stage(sampler_handle[e_sampler.CAPTURE], surface_get_texture(tl.planar_mirror_capture))
				gpu_set_texfilter_ext(sampler_handle[e_sampler.CAPTURE], true)
				if (surface_exists(render_surface_depth))
				{
					texture_set_stage(sampler_handle[e_sampler.DEPTH_BUFFER], surface_get_texture(render_surface_depth))
					gpu_set_texfilter_ext(sampler_handle[e_sampler.DEPTH_BUFFER], false)
				}
				if (surface_exists(render_surface_glow))
				{
					texture_set_stage(sampler_handle[e_sampler.BASE_EMISSION], surface_get_texture(render_surface_glow))
					gpu_set_texfilter_ext(sampler_handle[e_sampler.BASE_EMISSION], false)
				}
				render_set_uniform_vec2(e_uniform.CAPTURE_TEXEL, 1 / max(1, capw), 1 / max(1, caph))
				render_set_uniform_vec2(e_uniform.SCREEN_SIZE, render_width, render_height)
				render_set_uniform_color(e_uniform.TINT, tl.planar_mirror_tint, 1)
				render_set_uniform(e_uniform.ROUGHNESS, tl.planar_mirror_roughness)
				render_set_uniform(e_uniform.MIX, tl.planar_mirror_mix)
				render_set_uniform(e_uniform.NEAR, depth_near)
				render_set_uniform(e_uniform.FAR, depth_far)
				render_set_uniform(e_uniform.HDR_RANGE, 1)
				render_set_uniform_int(e_uniform.EMISSION_MODE, 0)
				render_set_uniform_int(e_uniform.USE_PACKED_HDR, 0)
			}
			matrix_set(matrix_world, tl.matrix_render)
			vbuffer_render(tl.temp.shape_vbuffer)
			with (render_shader_obj)
				shader_clear()
		}
		
		matrix_world_reset()
		gpu_set_zwriteenable(true)
		render_world_done()
	}
	surface_reset_target()
	
	return finalsurf
}
