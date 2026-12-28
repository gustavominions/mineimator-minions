/// @arg dx
/// @arg dy
/// @arg sensitivity
function view_nav_orbit_step(delta_x, delta_y, sens)
{
	cam_work_angle_look_xy -= delta_x * sens
	cam_work_angle_look_z = clamp(cam_work_angle_look_z + delta_y * sens, -89.9, 89.9)
}
