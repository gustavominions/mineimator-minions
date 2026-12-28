/// @arg filename
/// @arg [setname]

function render_preset_load(fn, setname = true)
{
	if (!file_exists_lib(fn))
		return false
		
	log("Loading render preset", fn)
		
	// Decode
	var map = json_load(fn);
	if (!ds_map_valid(map))
	{
		ds_map_destroy(map)
		return false
	}
		
	if (!is_real(map[?"format"]))
	{
		ds_map_destroy(map)
		return false
	}
	
	// Format
	load_format = map[?"format"]
	var settings = map[?"render"];
	var createdin = map[?"created_in"];
	var legacyvexel = false;
	if (load_format = 38 && is_string(createdin) && ds_map_valid(settings))
		legacyvexel = string_pos("Mine-imator Vexel Build v", createdin) = 1 &&
			is_real(settings[?"render_samples"])

	if (!legacyvexel && (load_format < e_render_settings.FORMAT_210 ||
		load_format > render_settings_format))
	{
		ds_map_destroy(map)
		return false
	}
		
	log("load_format", load_format)
	
	// Use the filename as the preset name
	if (setname)
		name = filename_new_ext(filename_name(fn), "")
		
	// Settings
	if (legacyvexel)
		project_load_legacy_render(settings, id)
	else if (!render_preset_load_settings(settings))
	{
		ds_map_destroy(map)
		return false
	}
	
	ds_map_destroy(map)
	
	return true
}
