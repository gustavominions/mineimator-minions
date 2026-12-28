function volume_simulation_bake_cache_directory(tl)
{
	var base = (project_folder != "" ? project_folder : file_directory_get());
	return base + "/.mine-imator-volume-cache/" + tl.save_id
}
