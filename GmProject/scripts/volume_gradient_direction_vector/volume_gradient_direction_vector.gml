/// @arg dir_index

function volume_gradient_direction_vector(dir_index)
{
	switch (round(dir_index))
	{
		case 0: return vec3(0, 0, 1)
		case 1: return vec3(0, 0, -1)
		case 2: return vec3(1, 0, 0)
		case 3: return vec3(-1, 0, 0)
		case 4: return vec3(0, 1, 0)
		case 5: return vec3(0, -1, 0)
		default: return vec3(0, 0, 1)
	}
}
