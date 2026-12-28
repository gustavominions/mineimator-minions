/// @arg tl
function bend_ik_has_limits(tl)
{
	if (tl = null || !instance_exists(tl) || tl.model_part = null)
		return false
	return (tl.model_part.bend_part != null)
}
