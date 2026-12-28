function popup_about_draw()
{
	// Header
	draw_box(dx, dy, dw, 128, false, c_overlay, a_overlay)
	
	// Logo
	gpu_set_tex_filter(true)
	draw_sprite_ext(spr_logo, 0, dx + dw / 2, dy + 54, .75, .75, 0, c_white, draw_get_alpha())
	gpu_set_tex_filter(false)
	
	// Program info
	draw_set_font(font_value)
	
	var width, textx;
	content_text = text_get("about/version", version_get()) + text_get("about/release_date", mineimator_version_date)
	width = string_width(content_text)
	textx = floor(dx + dw/2 - width/2)
	
	var version = text_get("about/version", version_get()) + (trial_version ? " " + text_get("startup/trial") : "");
	draw_button_text(version, textx, dy + 98, open_url, link_website, link_website)
	textx += string_width(version)
	
	draw_label(text_get("about/release_date", mineimator_version_date), textx, dy + 98, fa_left, fa_bottom, c_text_secondary, a_text_secondary)
	
	// Minecraft credits
	var mctext, mctextx;
	mctext = string_width(text_get("about/minecraft_pre") + text_get("about/minecraft"))
	mctextx = floor(content_x + (content_width/2) - (mctext/2))
	draw_label(text_get("about/minecraft_pre"), mctextx, dy + 98 + 19, fa_left, fa_bottom, c_text_secondary, a_text_secondary)
	mctextx += string_width(text_get("about/minecraft_pre"))
	draw_button_text(text_get("about/minecraft"), mctextx, dy + 98 + 19, open_url, link_minecraft, link_minecraft)
	
	// Button links
	var buttonx, buttony;
	buttonx = content_x + 12
	buttony = content_y + content_height - (12 + 28)
	
	if (draw_button_icon("about/site", buttonx, buttony, 24, 24, false, icons.WORLD, null, false, "about/site"))
		open_url(link_website)
	
	if (draw_button_icon("about/forums", buttonx + (30), buttony, 24, 24, false, icons.COMMENTS, null, false, "about/forums"))
		open_url(link_forums)
	
	if (draw_button_icon("about/twitter", buttonx + (30 * 2), buttony, 24, 24, false, icons.TWITTER, null, false, "about/twitter"))
		open_url(link_twitter)
	
	if (draw_button_icon("about/discord", buttonx + (30 * 3), buttony, 24, 24, false, icons.DISCORD, null, false, "about/discord"))
		open_url(link_discord)
	
	if (trial_version)
	{
		popup_current.button_data[1][e_popup_button.NAME] = "about/upgrade"
		popup_current.button_data[1][e_popup_button.ICON] = icons.KEY
	}
	else
	{
		popup_current.button_data[1][e_popup_button.NAME] = "about/donate"
		popup_current.button_data[1][e_popup_button.ICON] = icons.DONATE
	}
	
	dx = content_x + 64
	dy += 128 + 48
	
	// Created by
	var devlink = "https://www.stuffbydavid.com";
	dy += 12
	draw_label(text_get("about/created_by"), dx, dy, fa_left, fa_bottom, c_text_tertiary, a_text_tertiary, font_subheading)
	dy += 26
	draw_button_text("David Andrei", dx, dy, open_url, devlink, devlink, font_label)
	
	// Development (Original + Vexel Build)
	dy += 34
	draw_label(text_get("about/mod_development_vexel"), dx, dy, fa_left, fa_bottom, c_text_tertiary, a_text_tertiary, font_subheading)
	dy += 26
	draw_button_text("Invix", dx, dy, open_url, "https://x.com/InvixGG", "https://x.com/InvixGG", font_label)
	dy += 19
	draw_button_text("Kranky", dx, dy, open_url, "https://x.com/van_houtum", "https://x.com/van_houtum", font_label)
	dy += 19
	draw_button_text("FrostyIzHere", dx, dy, open_url, "https://x.com/FrostyIzHere", "https://x.com/FrostyIzHere", font_label)
	
	// UI/Branding
	dy += 34
	draw_label(text_get("about/ui_branding_vexel"), dx, dy, fa_left, fa_bottom, c_text_tertiary, a_text_tertiary, font_subheading)
	dy += 26
	draw_label("Invix, ReddiLuvsCola, Voxy", dx, dy, fa_left, fa_bottom, c_text_secondary, a_text_secondary, font_label)
	
	dx += 130 + 24
	dy = content_y + 176
	
	// Beta testing (Vexel Build)
	dy += 12
	draw_label(text_get("about/beta_testing_vexel"), dx, dy, fa_left, fa_bottom, c_text_tertiary, a_text_tertiary, font_subheading)
	dy += 26
	
	var list = [
		"AntPlayz",
		"BNMBrandonMI",
		"Chrisation",
		"Em Z",
		"EvelynAnimation",
		"FLRX",
		"IssacFelix",
		"JakeandMason",
		"Just Crafting Table",
		"WinnythailandFX",
		"David",
		"Nimi",
		"mbanders",
		"Wolviza",
		"CreeZ",
		"LensKase23",
		"Azaron",
		"Nirwandra",
		"Randi(11X)Stres"
	];
	
	for (var i = 0; i < array_length(list); i++)
	{
		draw_label(list[i], dx, dy, fa_left, fa_bottom, c_text_secondary, a_text_secondary, font_label)
		dy += 19
		
		if (i = 9)
		{
			dx += 130 + 24
			dy = content_y + 176 + 12 + 26
		}
	}
}
