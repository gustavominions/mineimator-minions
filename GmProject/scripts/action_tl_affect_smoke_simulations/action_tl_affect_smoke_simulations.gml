function action_tl_affect_smoke_simulations(enable)
{
	with (obj_timeline)
		if (selected)
			smoke_sim_affect_simulations = enable
}
