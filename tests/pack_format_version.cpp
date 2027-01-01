#include "../CppProject/World/PackFormatVersion.hpp"
#include <cassert>
#include <cstdio>

using namespace CppProject;

int main()
{
	const auto lower = PackFormatVersion::Create(69, std::nullopt, false);
	const auto upper = PackFormatVersion::Create(69, std::nullopt, true);
	assert(lower && upper && lower->minor == 0 && upper->minor == std::numeric_limits<int32_t>::max());
	assert(ModernPackFormat(lower, upper) == 69);
	const auto minor1 = PackFormatVersion::Create(69, 1, false);
	const auto minor2 = PackFormatVersion::Create(69, 2, true);
	assert(ModernPackFormat(minor1, minor2) == 69);
	assert(ModernPackFormat(minor2, minor1) == std::nullopt);
	assert(ModernPackFormat(minor2, PackFormatVersion::Create(70, 0, true)) == 69);
	assert(!ModernPackFormat(PackFormatVersion::Create(64, std::nullopt, false), upper));
	assert(!ModernPackFormat(lower, std::nullopt));
	assert(!ModernPackFormat(std::nullopt, upper));
	assert(!PackFormatVersion::Create(69.5, 0, false));
	assert(!PackFormatVersion::Create(69, -1, true));
	assert(!PackFormatVersion::Create(69, 1.5, false));
	std::puts("modern pack format range passed");
}
