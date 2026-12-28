/// @arg base_name
function timeline_model_cycle_name(base_name)
{
	var idx = 1;
	var candidate = base_name;
	var found = true;
	while (found)
	{
		found = false
		with (obj_timeline)
			if (display_name = candidate)
				found = true
		if (found)
		{
			idx++
			candidate = base_name + " (" + string(idx) + ")"
		}
	}
	return candidate
}
