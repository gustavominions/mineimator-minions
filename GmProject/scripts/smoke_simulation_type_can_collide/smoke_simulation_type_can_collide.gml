/// @arg tl_type

function smoke_simulation_type_can_collide(t)
{
	switch (t)
	{
		case e_tl_type.CHARACTER:
		case e_tl_type.MODEL:
		case e_tl_type.MODEL_PART:
		case e_tl_type.SCENERY:
		case e_tl_type.BLOCK:
		case e_tl_type.SPECIAL_BLOCK:
		case e_tl_type.CUBE:
		case e_tl_type.CONE:
		case e_tl_type.CYLINDER:
		case e_tl_type.SPHERE:
		case e_tl_type.SURFACE:
			return true
	}
	return false
}
