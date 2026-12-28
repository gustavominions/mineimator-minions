function action_tl_planar_mirror(enable)
{
	if (history_undo)
	{
		with (history_data)
			for (var t = 0; t < save_var_amount; t++)
				with (save_id_find(save_var_save_id[t]))
					planar_mirror = other.save_var_old_value[t]
	}
	else if (history_redo)
	{
		with (history_data)
			for (var t = 0; t < save_var_amount; t++)
				with (save_id_find(save_var_save_id[t]))
					planar_mirror = other.save_var_new_value[t]
	}
	else
	{
		var hobj = history_save_var_start(action_tl_planar_mirror, false);
		with (obj_timeline)
			if (selected && type = e_tl_type.SURFACE)
			{
				with (hobj)
					history_save_var(other.id, other.planar_mirror, enable)
				planar_mirror = enable
			}
	}
}
