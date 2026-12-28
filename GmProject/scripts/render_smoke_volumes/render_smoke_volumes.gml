/// @arg finalsurf
/// Renders active 3D Eulerian smoke domains into a half-res volume buffer and composites
/// them onto finalsurf with Vexel's depth/normal-aware shader_final_volume_composite.

function render_smoke_volumes(finalsurf)
{
	if (!app.project_render_smoke_simulation)
		return finalsurf
	
	var has_smoke = false;
	with (obj_timeline)
	{
		if (smoke_sim_enabled && !hide && smoke_sim_surface != null && sprite_exists(smoke_sim_surface))
		{
			has_smoke = true
			break
		}
	}
	if (!has_smoke)
		return finalsurf
	
	var volw = max(32, floor(render_width * 0.5));
	var volh = max(32, floor(render_height * 0.5));
	render_surface_smoke_vol = surface_require(render_surface_smoke_vol, volw, volh, false, true)
	
	// Pass 1: render 3D smoke domains into half-res volume buffer
	surface_set_target(render_surface_smoke_vol)
	{
		draw_clear_alpha(c_black, 0)
		render_world_start(depth_far)
		gpu_set_ztestenable(true)
		gpu_set_zwriteenable(false)
		gpu_set_blendmode(bm_normal)
		
		with (obj_timeline)
		{
			if (!smoke_sim_enabled || hide || smoke_sim_surface = null || !sprite_exists(smoke_sim_surface))
				continue
			if (temp = null || temp.shape_vbuffer = null)
				continue
			
			render_shader_obj = shader_map[?shader_color_fog]
			with (render_shader_obj)
				shader_use()
			
			matrix_set(matrix_world, matrix_render)
			render_set_texture(null, sprite_get_texture(smoke_sim_surface, 0))
			vbuffer_render(temp.shape_vbuffer)
			
			with (render_shader_obj)
				shader_clear()
		}
		
		matrix_world_reset()
		gpu_set_zwriteenable(true)
		render_world_done()
	}
	surface_reset_target()
	
	// Pass 2: bilateral depth/normal-aware composite via shader_final_volume_composite
	var resultsurf = render_high_get_apply_surface();
	gpu_set_texrepeat(false)
	surface_set_target(resultsurf)
	{
		draw_clear_alpha(c_black, 0)
		render_shader_obj = shader_map[?shader_final_volume_composite]
		with (render_shader_obj)
		{
			shader_use()
			texture_set_stage(sampler_handle[e_sampler.VOLUME_BUFFER], surface_get_texture(render_surface_smoke_vol))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.VOLUME_BUFFER], true)
			texture_set_stage(sampler_handle[e_sampler.VOLUME_EXTINCTION_BUFFER], surface_get_texture(render_surface_smoke_vol))
			gpu_set_texfilter_ext(sampler_handle[e_sampler.VOLUME_EXTINCTION_BUFFER], true)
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
			render_set_uniform_vec2(e_uniform.VOLUME_BUFFER_SIZE, volw, volh)
			render_set_uniform_vec2(e_uniform.SCREEN_SIZE, render_width, render_height)
			render_set_uniform(e_uniform.BLUR_STRENGTH, 1)
			render_set_uniform(e_uniform.NORMAL_BUFFER_SCALE, 1)
		}
		draw_surface_exists(finalsurf, 0, 0)
		with (render_shader_obj)
			shader_clear()
	}
	surface_reset_target()
	gpu_set_texrepeat(true)
	
	return resultsurf
}
