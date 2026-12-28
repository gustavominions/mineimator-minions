function render_planar_mirrors_release_captures()
{
	with (obj_timeline)
	{
		if (surface_exists(planar_mirror_capture))
			surface_free(planar_mirror_capture)
		planar_mirror_capture = null
	}
	ds_list_clear(render_planar_mirror_list)
}
