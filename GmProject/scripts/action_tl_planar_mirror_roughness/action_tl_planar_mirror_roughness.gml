function action_tl_planar_mirror_roughness(value, add)
{
	var v = value / 100;
	with (obj_timeline)
		if (selected && type = e_tl_type.SURFACE)
			planar_mirror_roughness = clamp(planar_mirror_roughness * add + v, 0, 1)
}
