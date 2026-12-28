/// @arg dim_id
function world_import_dimension_name(dim_id)
{
	switch (dim_id)
	{
		case "overworld": return "Overworld"
		case "nether": return "The Nether"
		case "end": return "The End"
		default: return string(dim_id)
	}
}
