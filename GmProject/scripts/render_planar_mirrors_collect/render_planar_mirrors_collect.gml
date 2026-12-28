function render_planar_mirrors_collect()
{
	ds_list_clear(render_planar_mirror_list)
	if (render_planar_capturing)
		return 0
	with (obj_timeline)
	{
		if (type = e_tl_type.SURFACE && planar_mirror && !hide && value_inherit[e_value.ALPHA] > 0)
		{
			if (ds_list_size(render_planar_mirror_list) < 4)
				ds_list_add(render_planar_mirror_list, id)
		}
	}
	return ds_list_size(render_planar_mirror_list)
}
