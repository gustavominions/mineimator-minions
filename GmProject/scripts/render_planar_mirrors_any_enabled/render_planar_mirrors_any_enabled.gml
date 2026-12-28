function render_planar_mirrors_any_enabled()
{
	if (render_planar_capturing)
		return false
	with (obj_timeline)
	{
		if (type = e_tl_type.SURFACE && planar_mirror && !hide && value_inherit[e_value.ALPHA] > 0)
			return true
	}
	return false
}
