function render_planar_mirrors_capture()
{
	var count = ds_list_size(render_planar_mirror_list);
	if (count <= 0 || render_planar_capturing)
		return 0
	
	render_planar_capturing = true
	var capw = max(64, floor(render_width * 0.5));
	var caph = max(64, floor(render_height * 0.5));
	var save_from = cam_from;
	var save_to = cam_to;
	var save_up = cam_up;
	var save_w = render_width;
	var save_h = render_height;
	
	for (var i = 0; i < count; i++)
	{
		var tl = render_planar_mirror_list[|i];
		if (!instance_exists(tl))
			continue
		
		var orig = point3D(tl.matrix_render[MAT_X], tl.matrix_render[MAT_Y], tl.matrix_render[MAT_Z]);
		var norm = vec3_normalize(vec3(tl.matrix_render[8], tl.matrix_render[9], tl.matrix_render[10]));
		// Ensure normal faces camera
		var to_cam = vec3_sub(save_from, orig);
		if (vec3_dot(to_cam, norm) < 0)
			norm = vec3_mul(norm, -1)
		
		var refl_from = render_planar_reflect_point(save_from, orig, norm);
		var refl_to = render_planar_reflect_point(save_to, orig, norm);
		var refl_up = render_planar_reflect_vector(save_up, norm);
		
		tl.planar_mirror_capture = surface_require(tl.planar_mirror_capture, capw, caph, false, true)
		
		var old_hide = tl.hide;
		tl.hide = true
		cam_from = refl_from
		cam_to = refl_to
		cam_up = refl_up
		render_width = capw
		render_height = caph
		
		surface_set_target(tl.planar_mirror_capture)
		{
			draw_clear_alpha(app.env_sky_color_final, 1)
			render_world_start(depth_far)
			render_world_sky()
			render_world(e_render_mode.COLOR_FOG_LIGHTS)
			render_world_done()
		}
		surface_reset_target()
		
		tl.hide = old_hide
	}
	
	cam_from = save_from
	cam_to = save_to
	cam_up = save_up
	render_width = save_w
	render_height = save_h
	render_planar_capturing = false
}
