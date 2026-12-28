/// @arg candidate_dir
/// @arg target_dir
function bend_ik_best_fit_score(cand_dir, target_dir)
{
	return vec3_dot(vec3_normalize(cand_dir), vec3_normalize(target_dir))
}
