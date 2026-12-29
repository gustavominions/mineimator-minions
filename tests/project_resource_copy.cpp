#include "../CppProject/Library/ProjectResourceCopy.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using CppProject::CopySceneryFiles;

static void require(bool condition)
{
	if (!condition)
		throw std::runtime_error("scenery copy regression");
}

static std::string read(const fs::path& path)
{
	std::ifstream file(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

static void write(const fs::path& path, const std::string& contents)
{
	std::ofstream file(path, std::ios::binary);
	file.write(contents.data(), contents.size());
	file.close();
	require(bool(file));
}

struct Fixture
{
	fs::path root;
	Fixture()
	{
		const auto base = fs::temp_directory_path();
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		for (int i = 0; i < 100; ++i)
		{
			auto path = base / ("minions-scenery-" + std::to_string(stamp) + "-" + std::to_string(i));
			if (fs::create_directory(path))
			{
				root = path;
				return;
			}
		}
		throw std::runtime_error("could not create test directory");
	}
	~Fixture()
	{
		std::error_code error;
		fs::remove_all(root, error);
	}
};

int main()
{
	Fixture fixture;
	const auto source = fixture.root / "source";
	const auto sourceCache = fixture.root / "source.meshcache";
	const auto destination = fixture.root / "destination";
	const auto destinationCache = fixture.root / "destination.meshcache";

	auto exists = [](const fs::path& path) { return fs::exists(path); };
	auto copy = [](const fs::path& from, const fs::path& to)
	{
		std::error_code error;
		return fs::copy_file(from, to, fs::copy_options::none, error);
	};
	auto save = [&] { return CopySceneryFiles(source, destination, sourceCache, destinationCache, exists, copy); };
	require(save());
	require(!exists(destination) && !exists(destinationCache));

	const std::string sourceBytes("source\0bytes", 12);
	const std::string cacheBytes("cache\0bytes", 11);
	write(sourceCache, cacheBytes);
	require(save());
	require(!exists(destination) && read(destinationCache) == cacheBytes);
	fs::remove(destinationCache);
	fs::remove(sourceCache);

	write(source, sourceBytes);
	require(save());
	require(read(destination) == sourceBytes && !exists(destinationCache));
	fs::remove(destination);

	write(sourceCache, cacheBytes);
	require(save());
	require(read(destination) == sourceBytes && read(destinationCache) == cacheBytes);
	fs::remove(destination);
	fs::remove(destinationCache);

	int copies = 0;
	auto countedCopy = [&](const fs::path& from, const fs::path& to)
	{
		++copies;
		return copy(from, to);
	};
	require(CopySceneryFiles(source, source, sourceCache, sourceCache, exists, countedCopy));
	require(copies == 0);
	fs::create_directory(destination);
	require(!CopySceneryFiles(source, destination, sourceCache, destinationCache, exists, countedCopy));
	require(copies == 1 && !exists(destinationCache));
	fs::remove(destination);

	fs::create_directory(destinationCache);
	require(!save());
	require(read(destination) == sourceBytes && fs::is_directory(destinationCache));
	require(read(source) == sourceBytes && read(sourceCache) == cacheBytes);
	return 0;
}
