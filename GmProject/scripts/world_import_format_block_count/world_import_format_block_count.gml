/// @arg count
function world_import_format_block_count(cnt)
{
	if (cnt >= 1000000)
		return string_format(cnt / 1000000, 1, 2) + "M"
	if (cnt >= 1000)
		return string_format(cnt / 1000, 1, 1) + "K"
	return string(round(cnt))
}
