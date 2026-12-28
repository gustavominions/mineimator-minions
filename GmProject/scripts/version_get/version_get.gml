function version_get()
{
	var version = "Mine-imator " + mineimator_version_sub + " v" + mineimator_version;
	
	if (mineimator_version_extra != "")
		version += " (" + mineimator_version_extra + ")"
		
	return version
}