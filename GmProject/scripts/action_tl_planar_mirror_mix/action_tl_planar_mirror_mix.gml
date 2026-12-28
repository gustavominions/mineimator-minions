function action_tl_planar_mirror_mix(value, add)
{
	var v = value / 100;
	with (obj_timeline)
		if (selected && type = e_tl_type.SURFACE)
			planar_mirror_mix = clamp(planar_mirror_mix * add + v, 0, 1)
}
