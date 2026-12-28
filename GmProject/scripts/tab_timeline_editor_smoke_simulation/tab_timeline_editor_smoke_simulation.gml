function tab_timeline_editor_smoke_simulation()
{
	tab_control_switch()
	draw_button_collapse("timeline_editor/smoke_simulation", collapse_map[?"timeline_editor/smoke_simulation"], action_tl_frame_smoke_enabled, tl_edit.smoke_sim_enabled, "timeline_editor/smoke_simulation/name", "timeline_editor/smoke_simulation/tip")
	tab_next()
	
	if (tl_edit.smoke_sim_enabled && collapse_map[?"timeline_editor/smoke_simulation"])
	{
		tab_collapse_start()
		
		tab_control_switch()
		draw_switch("timeline_editor/smoke_simulation/emit", dx, dy, tl_edit.smoke_sim_emit, action_tl_frame_smoke_emit)
		tab_next()
		
		tab_control_switch()
		draw_switch("timeline_editor/smoke_simulation/live_preview", dx, dy, tl_edit.smoke_sim_live_preview, action_tl_frame_smoke_live_preview)
		tab_next()
		
		tab_control_meter()
		draw_meter("timeline_editor/smoke_simulation/density", dx, dy, dw, round(tl_edit.smoke_sim_density * 100), 0, 500, 100, 1, tab.appearance.tbx_glint_scale, action_tl_frame_smoke_density)
		tab_next()
		
		tab_control_meter()
		draw_meter("timeline_editor/smoke_simulation/buoyancy", dx, dy, dw, round(tl_edit.smoke_sim_buoyancy * 100), -200, 500, 50, 1, tab.appearance.tbx_glint_speed, action_tl_frame_smoke_buoyancy)
		tab_next()
		
		tab_control_meter()
		draw_meter("timeline_editor/smoke_simulation/dissipation", dx, dy, dw, round(tl_edit.smoke_sim_dissipation * 100), 50, 100, 98, 1, tab.appearance.tbx_glint_scale, action_tl_frame_smoke_dissipation)
		tab_next()
		
		tab_control_button_label()
		if (draw_button_label("timeline_editor/smoke_simulation/bake", dx, dy, dw, null, e_button.FILLED))
			action_tl_frame_smoke_bake()
		tab_next()
		
		tab_control_button_label()
		if (draw_button_label("timeline_editor/smoke_simulation/reset", dx, dy, dw, null, e_button.NORMAL))
			action_tl_frame_smoke_reset()
		tab_next()
		
		tab_collapse_end()
	}
}
