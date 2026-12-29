#pragma once

namespace CppProject
{
	template <class Path, class Exists, class Copy>
	bool CopySceneryFiles(const Path& source, const Path& destination,
		const Path& sourceCache, const Path& destinationCache, Exists exists, Copy copy)
	{
		if (source != destination && exists(source) && !copy(source, destination))
			return false;
		if (sourceCache != destinationCache && exists(sourceCache) && !copy(sourceCache, destinationCache))
			return false;
		return true;
	}
}
