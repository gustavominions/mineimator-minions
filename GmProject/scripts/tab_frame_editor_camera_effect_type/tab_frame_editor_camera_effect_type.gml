/// @arg effecttype

function tab_frame_editor_camera_effect_type(fxtype)
{
	var nameprefix = "frame_editor/camera_effect/";
	context_menu_group_temp = e_context_group.CAMERA
	
	switch (fxtype)
	{
		// Fade in/out
		case e_cam_fx.FADE:
		{
			if (frame_editor_child_section("frame_editor/fade", nameprefix + "fade", nameprefix + "fade_tip"))
			{
				tab_collapse_start()
				
				tab_control_meter()
				draw_meter(nameprefix + "fade", dx, dy, dw, round(tl_edit.value[e_value.MIX_PERCENT] * 100), 0, 100, 0, 1, tab.camera_effects.tbx_mix_percent, action_tl_frame_cam_fx_fade)
				tab_next()
				
				tab_control_color()
				draw_button_color(nameprefix + "fade/color", dx, dy, dw, tl_edit.value[e_value.MIX_COLOR], c_black, false, action_tl_frame_mix_color)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		case e_cam_fx.MOTION_BLUR:
		{
			if (frame_editor_child_section("frame_editor/motion_blur", nameprefix + "motion_blur", nameprefix + "motion_blur/tip"))
			{
				tab_collapse_start()
				tab_control_meter()
				draw_meter(nameprefix + "motion_blur/strength", dx, dy, dw, tl_edit.value[e_value.CAM_FX_MOTION_BLUR_STRENGTH] * 100, 0, 500, 100, 1, tab.camera_effects.tbx_motion_blur_strength, action_tl_frame_cam_fx_motion_blur_strength)
				tab_next()

				dy += 8
				draw_tooltip_label(nameprefix + "motion_blur/standard_info", icons.INFO, e_toast.INFO)
				tab_collapse_end()
			}
			break
		}

		// Camera shake
		case e_cam_fx.SHAKE:
		{
			if (frame_editor_child_section("frame_editor/shake", nameprefix + "shake", nameprefix + "shake/tip"))
			{
				tab_collapse_start()

				tab_control_meter()
				draw_meter(nameprefix + "shake/amount", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_SHAKE_STRENGTH_X] * 100), 0, 500, 100, 1, tab.camera_effects.tbx_shake_amount, action_tl_frame_cam_fx_shake_amount)
				tab_next()
				
				// Custom
				if (setting_advanced_mode)
				{
					tab_control_switch()
					draw_button_collapse("frame_editor/shake/custom", collapse_map[?"frame_editor/shake/custom"], null, true, nameprefix + "shake/custom")
					tab_next()

					if (collapse_map[?"frame_editor/shake/custom"])
					{
						tab_collapse_start()

						// Mode
						tab_control_togglebutton()
						togglebutton_add(nameprefix + "shake/rotational", null, 0, tl_edit.value[e_value.CAM_FX_SHAKE_MODE] = 0, action_tl_frame_cam_fx_shake_mode)
						togglebutton_add(nameprefix + "shake/positional", null, 1, tl_edit.value[e_value.CAM_FX_SHAKE_MODE] = 1, action_tl_frame_cam_fx_shake_mode)
						draw_togglebutton(nameprefix + "shake/mode", dx, dy)
						tab_next()

						// Strength
						axis_edit = X
						textfield_group_add(nameprefix + "shake/strength/x", round(tl_edit.value[e_value.CAM_FX_SHAKE_STRENGTH_X] * 100), 100, action_tl_frame_cam_fx_shake_strength, axis_edit, tab.camera_effects.tbx_shake_strength_x, null, 1, 0, no_limit)
						axis_edit = (setting_z_is_up ? Y : Z)
						textfield_group_add(nameprefix + "shake/strength/y", round(tl_edit.value[e_value.CAM_FX_SHAKE_STRENGTH_X + axis_edit] * 100), 100, action_tl_frame_cam_fx_shake_strength, axis_edit, tab.camera_effects.tbx_shake_strength_y, null, 1, 0, no_limit)
						axis_edit = (setting_z_is_up ? Z : Y)
						textfield_group_add(nameprefix + "shake/strength/z", round(tl_edit.value[e_value.CAM_FX_SHAKE_STRENGTH_X + axis_edit] * 100), 100, action_tl_frame_cam_fx_shake_strength, axis_edit, tab.camera_effects.tbx_shake_strength_z, null, 1, 0, no_limit)

						tab_control_textfield_group(true)
						draw_textfield_group(nameprefix + "shake/strength", dx, dy, dw, null, null, null, .01, true, true, 1)
						tab_next()

						// Speed
						axis_edit = X
						textfield_group_add(nameprefix + "shake/speed/x", round(tl_edit.value[e_value.CAM_FX_SHAKE_SPEED_X] * 100), 100, action_tl_frame_cam_fx_shake_speed, axis_edit, tab.camera_effects.tbx_shake_speed_x, null, 1, 0, no_limit)
						axis_edit = (setting_z_is_up ? Y : Z)
						textfield_group_add(nameprefix + "shake/speed/y", round(tl_edit.value[e_value.CAM_FX_SHAKE_SPEED_X + axis_edit] * 100), 100, action_tl_frame_cam_fx_shake_speed, axis_edit, tab.camera_effects.tbx_shake_speed_y, null, 1, 0, no_limit)
						axis_edit = (setting_z_is_up ? Z : Y)
						textfield_group_add(nameprefix + "shake/speed/z", round(tl_edit.value[e_value.CAM_FX_SHAKE_SPEED_X + axis_edit] * 100), 100, action_tl_frame_cam_fx_shake_speed, axis_edit, tab.camera_effects.tbx_shake_speed_z, null, 1, 0, no_limit)

						tab_control_textfield_group(true)
						draw_textfield_group(nameprefix + "shake/speed", dx, dy, dw, null, null, null, .01, true, true, 1)
						tab_next()

						tab_collapse_end(false)
					}
				}

				tab_collapse_end()
			}
			
			break
		}
		
		// Depth of field
		case e_cam_fx.DOF:
		{
			if (frame_editor_child_section("frame_editor/dof", nameprefix + "dof", nameprefix + "dof/tip"))
			{
				tab_collapse_start()

				draw_set_font(font_label)
				draw_label(string_limit(text_get(nameprefix + "dof/focus") + ":", dw), dx, dy - 3, fa_left, fa_top, c_text_secondary, a_text_secondary)
				
				tab_control_togglebutton()
				togglebutton_add(nameprefix + "dof/foreground", icons.PLAYER, 0, (tl_edit.value[e_value.CAM_FX_DOF_DEPTH] = 0 && tl_edit.value[e_value.CAM_FX_DOF_RANGE] = 100), action_tl_frame_cam_fx_dof_preset)
				togglebutton_add(nameprefix + "dof/background", icons.SCENERY, 1, (tl_edit.value[e_value.CAM_FX_DOF_DEPTH] = project_render_distance && tl_edit.value[e_value.CAM_FX_DOF_RANGE] = project_render_distance - 200), action_tl_frame_cam_fx_dof_preset)
				draw_togglebutton(nameprefix + "dof/focus", dx, dy + label_height + 8, true, false)
				tab_next()

				tab_control(ui_large_height)
				togglebutton_add(nameprefix + "dof/pick_focus_point", icons.PICKER, null, window_busy = "pick_depth", action_tl_frame_cam_fx_dof_pick)
				draw_togglebutton(nameprefix + "dof/pick_focus_point", dx, dy, true, false)
				tab_next()

				if (setting_advanced_mode)
				{
					tab_control_switch()
					draw_button_collapse("frame_editor/dof_custom", collapse_map[?"frame_editor/dof_custom"], null, true, nameprefix + "dof/custom")
					tab_next()

					if (collapse_map[?"frame_editor/dof_custom"])
					{
						tab_collapse_start()

						tab_control_dragger()
						draw_dragger(nameprefix + "dof/depth", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_DOF_DEPTH]), max(0.5, tl_edit.value[e_value.CAM_FX_DOF_DEPTH] / 50), 0, project_render_distance, 0, 1, tab.camera_effects.tbx_dof_depth, action_tl_frame_cam_fx_dof_depth)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "dof/range", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_DOF_RANGE]), max(0.5, tl_edit.value[e_value.CAM_FX_DOF_RANGE] / 50), 0, no_limit, 200, 1, tab.camera_effects.tbx_dof_range, action_tl_frame_cam_fx_dof_range)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "dof/fade_size", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_DOF_FADE_SIZE], 2, 0, no_limit, 100, 0, tab.camera_effects.tbx_dof_fade_size, action_tl_frame_cam_fx_dof_fade_size)
						tab_next()

						tab_control_meter()
						draw_meter(nameprefix + "dof/blur_size", dx, dy, dw, tl_edit.value[e_value.CAM_FX_DOF_BLUR_SIZE] * 100, 0, 10, 1.5, .01, tab.camera_effects.tbx_dof_blur_size, action_tl_frame_cam_fx_dof_blur_size)
						tab_next()

						tab_collapse_end(false)
					}
					
					tab_control_switch()
					draw_button_collapse("frame_editor/dof_bokeh", collapse_map[?"frame_editor/dof_bokeh"], null, true, nameprefix + "dof/bokeh")
					tab_next()

					if (collapse_map[?"frame_editor/dof_bokeh"])
					{
						tab_collapse_start()

						tab_control_meter()
						draw_meter(nameprefix + "dof/blur_ratio", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_DOF_BLUR_RATIO] * 100), -100, 100, 0, 1, tab.camera_effects.tbx_dof_blur_ratio, action_tl_frame_cam_fx_dof_blur_ratio)
						tab_next()

						tab_control_meter()
						draw_meter(nameprefix + "dof/bias", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_DOF_BIAS] * 10), 0, 100, 0, 1, tab.camera_effects.tbx_dof_bias, action_tl_frame_cam_fx_dof_bias)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "dof/threshold", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_DOF_THRESHOLD] * 100, .1, 0, no_limit * 100, 0, .1, tab.camera_effects.tbx_dof_threshold, action_tl_frame_cam_fx_dof_threshold)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "dof/gain", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_DOF_GAIN] * 100, .1, 0, no_limit * 100, 0, .1, tab.camera_effects.tbx_dof_gain, action_tl_frame_cam_fx_dof_gain)
						tab_next()

						tab_collapse_end(false)
					}

					tab_control_switch()
					draw_button_collapse("frame_editor/dof_fringe", collapse_map[?"frame_editor/dof_fringe"], action_tl_frame_cam_fx_dof_fringe, tl_edit.value[e_value.CAM_FX_DOF_FRINGE], nameprefix + "dof/fringe")
					tab_next()

					if (tl_edit.value[e_value.CAM_FX_DOF_FRINGE] && collapse_map[?"frame_editor/dof_fringe"])
					{
						tab_collapse_start()

						var snapval = (dragger_snap ? setting_snap_size_rotation : 0.1);

						// Wheels
						if (!app.panel_compact)
						{
							tab_control_wheel()
							axis_edit = X
							draw_wheel(nameprefix + "doffringeangleredwheel", floor(dx + dw/6), dy + 24, c_axisred, tl_edit.value[e_value.CAM_FX_DOF_FRINGE_ANGLE_RED], -no_limit, no_limit, tl_edit.value_default[e_value.CAM_FX_DOF_FRINGE_ANGLE_RED], snapval, tab.camera_effects.tbx_dof_fringe_angle_red, action_tl_frame_cam_fx_dof_fringe_angle)
							axis_edit = Y
							draw_wheel(nameprefix + "doffringeanglegreenwheel", floor(dx + dw/2), dy + 24, c_axisgreen, tl_edit.value[e_value.CAM_FX_DOF_FRINGE_ANGLE_GREEN], -no_limit, no_limit, tl_edit.value_default[e_value.CAM_FX_DOF_FRINGE_ANGLE_GREEN], snapval, tab.camera_effects.tbx_dof_fringe_angle_green, action_tl_frame_cam_fx_dof_fringe_angle)
							axis_edit = Z
							draw_wheel(nameprefix + "doffringeanglebluewheel", floor(dx + dw - dw/6), dy + 24, c_axisblue, tl_edit.value[e_value.CAM_FX_DOF_FRINGE_ANGLE_BLUE], -no_limit, no_limit, tl_edit.value_default[e_value.CAM_FX_DOF_FRINGE_ANGLE_BLUE], snapval, tab.camera_effects.tbx_dof_fringe_angle_blue, action_tl_frame_cam_fx_dof_fringe_angle)
							tab_next()
						}

						// Textboxes
						axis_edit = X
						textfield_group_add(nameprefix + "dof/fringe/angle_red", tl_edit.value[e_value.CAM_FX_DOF_FRINGE_ANGLE_RED], tl_edit.value_default[e_value.CAM_FX_DOF_FRINGE_ANGLE_RED], action_tl_frame_cam_fx_dof_fringe_angle, axis_edit, tab.camera_effects.tbx_dof_fringe_angle_red)
						axis_edit = Y
						textfield_group_add(nameprefix + "dof/fringe/angle_green", tl_edit.value[e_value.CAM_FX_DOF_FRINGE_ANGLE_GREEN], tl_edit.value_default[e_value.CAM_FX_DOF_FRINGE_ANGLE_GREEN], action_tl_frame_cam_fx_dof_fringe_angle, axis_edit, tab.camera_effects.tbx_dof_fringe_angle_green)
						axis_edit = Z
						textfield_group_add(nameprefix + "dof/fringe/angle_blue", tl_edit.value[e_value.CAM_FX_DOF_FRINGE_ANGLE_BLUE], tl_edit.value_default[e_value.CAM_FX_DOF_FRINGE_ANGLE_BLUE], action_tl_frame_cam_fx_dof_fringe_angle, axis_edit, tab.camera_effects.tbx_dof_fringe_angle_blue)

						tab_control_textfield_group()
						draw_textfield_group(nameprefix + "doffringeangle", dx, dy, dw, 0.1, -no_limit, no_limit, snapval, false, true, 3)
						tab_next()

						// Offset
						axis_edit = X
						textfield_group_add(nameprefix + "dof/fringe/red", round(tl_edit.value[e_value.CAM_FX_DOF_FRINGE_RED] * 100), 100, action_tl_frame_cam_fx_dof_fringe_red, axis_edit, tab.camera_effects.tbx_dof_fringe_red)
						axis_edit = Y
						textfield_group_add(nameprefix + "dof/fringe/green", round(tl_edit.value[e_value.CAM_FX_DOF_FRINGE_GREEN] * 100), 100, action_tl_frame_cam_fx_dof_fringe_green, axis_edit, tab.camera_effects.tbx_dof_fringe_green)
						axis_edit = Z
						textfield_group_add(nameprefix + "dof/fringe/blue", round(tl_edit.value[e_value.CAM_FX_DOF_FRINGE_BLUE] * 100), 100, action_tl_frame_cam_fx_dof_fringe_blue, axis_edit, tab.camera_effects.tbx_dof_fringe_blue)

						tab_control_textfield_group(true)
						draw_textfield_group(nameprefix + "dof/fringe/offset", dx, dy, dw, 1, 0, no_limit, 1, true, true, 3)
						tab_next()

						tab_collapse_end(false)
					}
				}

				tab_collapse_end()
			}
			
			break
		}
		
		// Bloom
		case e_cam_fx.BLOOM:
		{
			if (frame_editor_child_section("frame_editor/bloom", nameprefix + "bloom", nameprefix + "bloom/tip"))
			{
				tab_collapse_start()

				tab_control_meter()
				draw_meter(nameprefix + "bloom/amount", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_BLOOM_INTENSITY] * 100), 0, 500, 100, 1, tab.camera_effects.tbx_bloom_amount, action_tl_frame_cam_fx_bloom_amount)
				tab_next()

				if (setting_advanced_mode)
				{
					tab_control_switch()
					draw_button_collapse("frame_editor/bloom/custom", collapse_map[?"frame_editor/bloom/custom"], null, true, nameprefix + "bloom/custom")
					tab_next()

					if (collapse_map[?"frame_editor/bloom/custom"])
					{
						tab_collapse_start()

						tab_control_dragger()
						draw_dragger(nameprefix + "bloom/radius", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_BLOOM_RADIUS] * 100), 1, 0, no_limit, 100, 1, tab.camera_effects.tbx_bloom_radius, action_tl_frame_cam_fx_bloom_radius)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "bloom/intensity", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_BLOOM_INTENSITY] * 100), 1, 0, no_limit, 100, 1, tab.camera_effects.tbx_bloom_intensity, action_tl_frame_cam_fx_bloom_intensity)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "bloom/threshold", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_BLOOM_THRESHOLD], 0.01, 0, no_limit, 0.85, 0.01, tab.camera_effects.tbx_bloom_threshold, action_tl_frame_cam_fx_bloom_threshold)
						tab_next()

						tab_control_dragger()
						draw_dragger(nameprefix + "bloom/transition", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_BLOOM_TRANSITION], 0.01, 0, no_limit, 0.5, 0.01, tab.camera_effects.tbx_bloom_transition, action_tl_frame_cam_fx_bloom_transition)
						tab_next()

						tab_control_meter()
						draw_meter(nameprefix + "bloom/ratio", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_BLOOM_RATIO] * 100), 0, 100, 0, 1, tab.camera_effects.tbx_bloom_ratio, action_tl_frame_cam_fx_bloom_ratio)
						tab_next()

						tab_control_color()
						draw_button_color(nameprefix + "bloom/blend", dx, dy, dw, tl_edit.value[e_value.CAM_FX_BLOOM_BLEND], c_white, false, action_tl_frame_cam_fx_bloom_blend)
						tab_next()

						tab_collapse_end(false)
					}
				}

				tab_collapse_end()
			}
			
			break
		}
		
		// Lens dirt
		case e_cam_fx.LENS_DIRT:
		{
			if (frame_editor_child_section("frame_editor/lens_dirt", nameprefix + "lens_dirt", nameprefix + "lens_dirt/tip"))
			{
				tab_collapse_start()

				// Lens dirt texture(TEXTURE_OBJ)
				var texobj, tex;
				texobj = tl_edit.value[e_value.TEXTURE_OBJ]
				tex = null

				if (texobj != null)
					content_text = texobj.display_name
				else
					content_text = text_get("list/none")

				if (texobj = null)
					content_text = text_get("list/default", content_text)

				if (texobj != null && texobj.type != e_tl_type.CAMERA) // Don't preview cameras
					tex = texobj.texture

				tab_control_menu(ui_large_height)
				draw_button_menu(nameprefix + "lens_dirt/texture", e_menu.LIST, dx, dy, dw, ui_large_height, tl_edit.value[e_value.TEXTURE_OBJ], content_text, action_tl_frame_texture_obj, false, tex)
				tab_next()

				// Affected by bloom
				tab_control_switch()
				draw_switch(nameprefix + "lens_dirt/bloom", dx, dy, tl_edit.value[e_value.CAM_FX_LENS_DIRT_BLOOM], action_tl_frame_cam_fx_lens_dirt_bloom)
				tab_next()

				// Affected by glow
				tab_control_switch()
				draw_switch(nameprefix + "lens_dirt/glow", dx, dy, tl_edit.value[e_value.CAM_FX_LENS_DIRT_GLOW], action_tl_frame_cam_fx_lens_dirt_glow)
				tab_next()

				// Radius
				tab_control_meter()
				draw_meter(nameprefix + "lens_dirt/radius", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_LENS_DIRT_RADIUS] * 100), 0, 300, 50, 1, tab.camera_effects.tbx_lens_dirt_radius, action_tl_frame_cam_fx_lens_dirt_radius)
				tab_next()

				// Intensity
				tab_control_meter()
				draw_meter(nameprefix + "lens_dirt/intensity", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_LENS_DIRT_INTENSITY] * 100), 0, 200, 80, 1, tab.camera_effects.tbx_lens_dirt_intensity, action_tl_frame_cam_fx_lens_dirt_intensity)
				tab_next()

				// Power
				tab_control_meter()
				draw_meter(nameprefix + "lens_dirt/power", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_LENS_DIRT_POWER] * 100), 100, 500, 150, 1, tab.camera_effects.tbx_lens_dirt_power, action_tl_frame_cam_fx_lens_dirt_power)
				tab_next()

				tab_collapse_end()
			}
			
			break
		}
		
		// Film grain
		case e_cam_fx.GRAIN:
		{
			if (frame_editor_child_section("frame_editor/grain", nameprefix + "grain", nameprefix + "grain/tip"))
			{
				tab_collapse_start()

				tab_control_meter()
				draw_meter(nameprefix + "grain/strength", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_GRAIN_STRENGTH] * 100), -100, 100, 10, 1, tab.camera_effects.tbx_grain_strength, action_tl_frame_cam_fx_grain_strength)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "grain/saturation", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_GRAIN_SATURATION] * 100), 0, 100, 10, 1, tab.camera_effects.tbx_grain_saturation, action_tl_frame_cam_fx_grain_saturation)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "grain/size", dx, dy, dw, tl_edit.value[e_value.CAM_FX_GRAIN_SIZE], 1, 10, 1, 1, tab.camera_effects.tbx_grain_size, action_tl_frame_cam_fx_grain_size)
				tab_next()

				tab_collapse_end()
			}
			
			break
		}
		
		// Vignette
		case e_cam_fx.VIGNETTE:
		{
			if (frame_editor_child_section("frame_editor/vignette", nameprefix + "vignette", nameprefix + "vignette/tip"))
			{
				tab_collapse_start()

				tab_control_meter()
				draw_meter(nameprefix + "vignette/radius", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VIGNETTE_RADIUS] * 100), 0, 100, 100, 1, tab.camera_effects.tbx_vignette_radius, action_tl_frame_cam_fx_vignette_radius)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "vignette/softness", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VIGNETTE_SOFTNESS] * 100), 0, 100, 50, 1, tab.camera_effects.tbx_vignette_softness, action_tl_frame_cam_fx_vignette_softness)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "vignette/strength", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VIGNETTE_STRENGTH] * 100), 0, 100, 100, 1, tab.camera_effects.tbx_vignette_strength, action_tl_frame_cam_fx_vignette_strength)
				tab_next()

				tab_control_color()
				draw_button_color(nameprefix + "vignette/color", dx, dy, dw, tl_edit.value[e_value.CAM_FX_VIGNETTE_COLOR], c_black, false, action_tl_frame_cam_fx_vignette_color)
				tab_next()

				tab_collapse_end()
			}
			
			break
		}
		
		// Chromatic aberration
		case e_cam_fx.CA:
		{
			if (frame_editor_child_section("frame_editor/ca", nameprefix + "ca", nameprefix + "ca/tip"))
			{
				tab_collapse_start()

				tab_control_meter()
				draw_meter(nameprefix + "ca/blur_amount", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_CA_BLUR_AMOUNT] * 100), 0, 100, 5, 1, tab.camera_effects.tbx_ca_blur_amount, action_tl_frame_cam_fx_ca_blur_amount)
				tab_next()

				tab_control_switch()
				draw_switch(nameprefix + "ca/distort_channels", dx, dy, tl_edit.value[e_value.CAM_FX_CA_DISTORT_CHANNELS], action_tl_frame_cam_fx_ca_distort_channels)
				tab_next()

				textfield_group_add(nameprefix + "ca/red_offset", round(tl_edit.value[e_value.CAM_FX_CA_RED_OFFSET] * 100), 12, action_tl_frame_cam_fx_ca_red_offset, X, tab.camera_effects.tbx_ca_red_offset)
				textfield_group_add(nameprefix + "ca/green_offset", round(tl_edit.value[e_value.CAM_FX_CA_GREEN_OFFSET] * 100), 8, action_tl_frame_cam_fx_ca_green_offset, X, tab.camera_effects.tbx_ca_green_offset)
				textfield_group_add(nameprefix + "ca/blue_offset", round(tl_edit.value[e_value.CAM_FX_CA_BLUE_OFFSET] * 100), 4, action_tl_frame_cam_fx_ca_blue_offset, X, tab.camera_effects.tbx_ca_blue_offset)

				tab_control_textfield_group(true)
				draw_textfield_group(nameprefix + "ca/offset", dx, dy, dw, 1, 0, no_limit, 1, true, true, 3)
				tab_next()

				tab_collapse_end()
			}
			
			break
		}
		
		// Distort
		case e_cam_fx.DISTORT:
		{
			if (frame_editor_child_section("frame_editor/distort", nameprefix + "distort", nameprefix + "distort/tip"))
			{
				tab_collapse_start()

				tab_control_switch()
				draw_switch(nameprefix + "distort/repeat", dx, dy, tl_edit.value[e_value.CAM_FX_DISTORT_REPEAT], action_tl_frame_cam_fx_distort_repeat)
				tab_next()

				tab_control_dragger()
				draw_dragger(nameprefix + "distort/zoom", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_DISTORT_ZOOM_AMOUNT] * 100, 1, snap_min, no_limit, 100, .01, tab.camera_effects.tbx_distort_zoom_amount, action_tl_frame_cam_fx_distort_zoom_amount)
				tab_next()

				tab_control_dragger()
				draw_dragger(nameprefix + "distort/amount", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_DISTORT_AMOUNT] * 100, .1, -no_limit * 100, no_limit * 100, 5, 0.01, tab.camera_effects.tbx_distort_amount, action_tl_frame_cam_fx_distort_amount)
				tab_next()

				tab_collapse_end(false)
			}
			
			break
		}
		
		case e_cam_fx.LIGHT_MANAGEMENT:
		{
			if (frame_editor_child_section("frame_editor/light_management", nameprefix + "light_management", nameprefix + "light_management/tip"))
			{
				tab_collapse_start()
				
				var tonemapper = tl_edit.value[e_value.CAM_FX_TONEMAPPER];
				if (tonemapper >= 0 && tonemapper < array_length(render_tonemapper_names))
					content_text = text_get("render/tonemapper/" + render_tonemapper_names[tonemapper])
				else
					content_text = text_get("render/tonemapper/none")
				
				tab_control_menu()
				draw_button_menu("render/tonemapper", e_menu.LIST, dx, dy, dw, 24, tl_edit.value[e_value.CAM_FX_TONEMAPPER], content_text, action_tl_frame_cam_fx_tonemapper)
				tab_next()
				
				tab_control_dragger()
				draw_dragger(nameprefix + "light_management/exposure", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_EXPOSURE], 0.01, 0, no_limit, 1, 0.01, tab.camera_effects.tbx_exposure, action_tl_frame_cam_fx_exposure)
				tab_next()
				
				tab_control_dragger()
				draw_dragger(nameprefix + "light_management/gamma", dx, dy, dragger_width, tl_edit.value[e_value.CAM_FX_GAMMA], 0.01, 0, no_limit, default_gamma, 0.01, tab.camera_effects.tbx_gamma, action_tl_frame_cam_fx_gamma)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Color correction+properties
		case e_cam_fx.COLOR_CORRECTION:
		{
			if (frame_editor_child_section("frame_editor/color_correction", nameprefix + "color_correction", nameprefix + "color_correction/tip"))
			{
				tab_collapse_start()
				
				tab_control_dragger()
				draw_dragger(nameprefix + "color_correction/contrast", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_CONTRAST] * 100), .1, 0, no_limit * 100, 0, 1, tab.camera_effects.tbx_contrast, action_tl_frame_cam_fx_clrcor_contrast)
				tab_next()
				
				tab_control_dragger()
				draw_dragger(nameprefix + "color_correction/brightness", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_BRIGHTNESS] * 100), .1, -no_limit * 100, no_limit * 100, 0, 1, tab.camera_effects.tbx_brightness, action_tl_frame_cam_fx_clrcor_brightness)
				tab_next()
				
				tab_control_dragger()
				draw_dragger(nameprefix + "color_correction/saturation", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_SATURATION] * 100), .1, 0, no_limit * 100, 100, 1, tab.camera_effects.tbx_saturation, action_tl_frame_cam_fx_clrcor_saturation)
				tab_next()
				
				tab_control_dragger()
				draw_dragger(nameprefix + "color_correction/vibrance", dx, dy, dragger_width, round(tl_edit.value[e_value.CAM_FX_VIBRANCE] * 100), .1, 0, no_limit * 100, 0, 1, tab.camera_effects.tbx_vibrance, action_tl_frame_cam_fx_clrcor_vibrance)
				tab_next()
				
				tab_control_color()
				draw_button_color(nameprefix + "color_correction/color_burn", dx, dy, dw, tl_edit.value[e_value.CAM_FX_COLOR_BURN], c_white, false, action_tl_frame_cam_fx_clrcor_color_burn)
				tab_next()
				
				tab_frame_editor_color(null, false)
				
				tab_collapse_end()
			}
			
			break
		}
		
		// VHS
		case e_cam_fx.VHS:
		{
			if (frame_editor_child_section("frame_editor/vhs", nameprefix + "vhs", nameprefix + "vhs/tip"))
			{
				tab_collapse_start()

				tab_control_meter()
				draw_meter(nameprefix + "vhs/distortion", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VHS_DISTORTION] * 100), -100, 100, 50, 1, tab.camera_effects.tbx_vhs_distortion, action_tl_frame_cam_fx_vhs_distortion)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "vhs/noise", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VHS_NOISE] * 100), -100, 100, 50, 1, tab.camera_effects.tbx_vhs_noise, action_tl_frame_cam_fx_vhs_noise)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "vhs/scanlines", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VHS_SCANLINES] * 100), -100, 100, 50, 1, tab.camera_effects.tbx_vhs_scanlines, action_tl_frame_cam_fx_vhs_scanlines)
				tab_next()

				tab_control_meter()
				draw_meter(nameprefix + "vhs/chroma_shift", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_VHS_CHROMA_SHIFT] * 100), -300, 300, 50, 1, tab.camera_effects.tbx_vhs_chroma_shift, action_tl_frame_cam_fx_vhs_chroma_shift)
				tab_next()

				tab_collapse_end()
			}
			
			break
		}
		
		// Pixelate
		case e_cam_fx.PIXELATE:
		{
			if (frame_editor_child_section("frame_editor/pixelate", nameprefix + "pixelate", nameprefix + "pixelate/tip"))
			{
				tab_collapse_start()
				
				tab_control_meter()
				draw_meter(nameprefix + "pixelate/amount", dx, dy, dw, tl_edit.value[e_value.CAM_FX_PIXELATE_AMOUNT], 1, 64, 4, 1, tab.camera_effects.tbx_pixelate_amount, action_tl_frame_cam_fx_pixelate_amount)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel SMAA
		case e_cam_fx.SMAA:
		{
			if (frame_editor_child_section("frame_editor/smaa", nameprefix + "smaa", nameprefix + "smaa/tip"))
			{
				tab_collapse_start()
				
				tab_control_meter()
				draw_meter(nameprefix + "smaa/power", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_SMAA_POWER] * 100), 0, 200, 100, 1, tab.camera_effects.tbx_smaa_power, action_tl_frame_cam_fx_smaa_power)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel Heat distortion
		case e_cam_fx.HEAT_DISTORTION:
		{
			if (frame_editor_child_section("frame_editor/heat_distortion", nameprefix + "heat_distortion", nameprefix + "heat_distortion/tip"))
			{
				tab_collapse_start()
				
				tab_control_meter()
				draw_meter(nameprefix + "heat_distortion/strength", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_HEAT_STRENGTH] * 1000), 0, 100, 10, 1, tab.camera_effects.tbx_heat_strength, action_tl_frame_cam_fx_heat_strength)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "heat_distortion/scale", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_HEAT_SCALE]), 1, 100, 10, 1, tab.camera_effects.tbx_heat_scale, action_tl_frame_cam_fx_heat_scale)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "heat_distortion/speed", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_HEAT_SPEED] * 100), 0, 500, 100, 1, tab.camera_effects.tbx_heat_speed, action_tl_frame_cam_fx_heat_speed)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel Outline
		case e_cam_fx.OUTLINE:
		{
			if (frame_editor_child_section("frame_editor/outline", nameprefix + "outline", nameprefix + "outline/tip"))
			{
				tab_collapse_start()
				
				tab_control_color()
				draw_button_color(nameprefix + "outline/color", dx, dy, dw, tl_edit.value[e_value.CAM_FX_OUTLINE_COLOR], c_black, false, action_tl_frame_cam_fx_outline_color)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "outline/radius", dx, dy, dw, tl_edit.value[e_value.CAM_FX_OUTLINE_RADIUS], 0.5, 10, 1, 0.1, tab.camera_effects.tbx_outline_radius, action_tl_frame_cam_fx_outline_radius)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "outline/power", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_OUTLINE_POWER] * 100), 0, 200, 100, 1, tab.camera_effects.tbx_outline_power, action_tl_frame_cam_fx_outline_power)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "outline/threshold_depth", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_OUTLINE_THRESHOLD_DEPTH] * 100), 0, 100, 10, 1, tab.camera_effects.tbx_outline_threshold_depth, action_tl_frame_cam_fx_outline_threshold_depth)
				tab_next()
				
				tab_control_switch()
				draw_switch(nameprefix + "outline/normal", dx, dy, tl_edit.value[e_value.CAM_FX_OUTLINE_NORMAL], action_tl_frame_cam_fx_outline_normal)
				tab_next()
				
				if (tl_edit.value[e_value.CAM_FX_OUTLINE_NORMAL])
				{
					tab_control_meter()
					draw_meter(nameprefix + "outline/threshold_normal", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_OUTLINE_THRESHOLD_NORMAL] * 100), 0, 100, 40, 1, tab.camera_effects.tbx_outline_threshold_normal, action_tl_frame_cam_fx_outline_threshold_normal)
					tab_next()
				}
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel Curves
		case e_cam_fx.CURVES:
		{
			if (frame_editor_child_section("frame_editor/curves", nameprefix + "curves", nameprefix + "curves/tip"))
			{
				tab_collapse_start()
				
				tab_control_color()
				draw_button_color(nameprefix + "curves/black", dx, dy, dw, tl_edit.value[e_value.CAM_FX_CURVES_BLACK], c_black, false, action_tl_frame_cam_fx_curves_black)
				tab_next()
				
				tab_control_color()
				draw_button_color(nameprefix + "curves/white", dx, dy, dw, tl_edit.value[e_value.CAM_FX_CURVES_WHITE], c_white, false, action_tl_frame_cam_fx_curves_white)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel Remove background
		case e_cam_fx.REMOVE_BACKGROUND:
		{
			if (frame_editor_child_section("frame_editor/remove_background", nameprefix + "remove_background", nameprefix + "remove_background/tip"))
			{
				tab_collapse_start()
				
				tab_control_switch()
				draw_switch(nameprefix + "remove_background/enable", dx, dy, tl_edit.value[e_value.CAM_FX_REMOVE_BACKGROUND_ENABLE], action_tl_frame_cam_fx_remove_background_enable)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel Bilateral blur
		case e_cam_fx.BILATERAL_BLUR:
		{
			if (frame_editor_child_section("frame_editor/bilateral_blur", nameprefix + "bilateral_blur", nameprefix + "bilateral_blur/tip"))
			{
				tab_collapse_start()
				
				tab_control_meter()
				draw_meter(nameprefix + "bilateral_blur/radius", dx, dy, dw, tl_edit.value[e_value.CAM_FX_BILATERAL_RADIUS], 0.5, 8, 2, 0.1, tab.camera_effects.tbx_bilateral_radius, action_tl_frame_cam_fx_bilateral_radius)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "bilateral_blur/depth_sigma", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_BILATERAL_DEPTH_SIGMA] * 100), 1, 100, 10, 1, tab.camera_effects.tbx_bilateral_depth_sigma, action_tl_frame_cam_fx_bilateral_depth_sigma)
				tab_next()
				
				tab_control_meter()
				draw_meter(nameprefix + "bilateral_blur/normal_sigma", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_BILATERAL_NORMAL_SIGMA] * 100), 1, 100, 25, 1, tab.camera_effects.tbx_bilateral_normal_sigma, action_tl_frame_cam_fx_bilateral_normal_sigma)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
		
		// Vexel Emission glow
		case e_cam_fx.EMISSION_GLOW:
		{
			if (frame_editor_child_section("frame_editor/emission_glow", nameprefix + "emission_glow", nameprefix + "emission_glow/tip"))
			{
				tab_collapse_start()
				
				tab_control_meter()
				draw_meter(nameprefix + "emission_glow/intensity", dx, dy, dw, round(tl_edit.value[e_value.CAM_FX_EMISSION_GLOW_INTENSITY] * 100), 0, 400, 100, 1, tab.camera_effects.tbx_emission_glow_intensity, action_tl_frame_cam_fx_emission_glow_intensity)
				tab_next()
				
				tab_collapse_end()
			}
			
			break
		}
	}
	
	context_menu_group_temp = null
}
