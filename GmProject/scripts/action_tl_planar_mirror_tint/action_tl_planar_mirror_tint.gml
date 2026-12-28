function action_tl_planar_mirror_tint(color)
{
	with (obj_timeline)
		if (selected && type = e_tl_type.SURFACE)
			planar_mirror_tint = color
}
