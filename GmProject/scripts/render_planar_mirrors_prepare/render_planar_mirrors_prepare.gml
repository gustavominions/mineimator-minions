function render_planar_mirrors_prepare()
{
	if (render_planar_capturing)
		return 0
	if (render_planar_mirrors_collect() > 0)
		render_planar_mirrors_capture()
}
