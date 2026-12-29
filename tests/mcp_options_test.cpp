#include "../CppProject/Mcp/McpOptions.hpp"

#include <cstdlib>
#include <initializer_list>

using CppProject::ParseMcpOptions;

static CppProject::McpOptions parse(std::initializer_list<const char*> args)
{
	return ParseMcpOptions(int(args.size()), args.begin(), 47321);
}

static void check(bool condition)
{
	if (!condition)
		std::abort();
}

int main()
{
	auto options = parse({ "minions" });
	check(options.port == 47321 && options.enabled && !options.stdio && !options.error);

	options = parse({ "minions", "--mcp-stdio", "--mcp-port", "65535" });
	check(options.port == 65535 && options.stdio && options.enabled && !options.error);

	options = parse({ "minions", "--no-mcp", "--mcp-port", "1", "--mcp-port", "100" });
	check(options.port == 100 && !options.enabled && !options.stdio && !options.error);

	check(parse({ "minions", "--mcp-port" }).error);
	for (const char* value : { "", "0", "-1", "+1", "65536", "999999999999", "42x", "--no-mcp", " 80" })
		check(parse({ "minions", "--mcp-port", value }).error);
	check(!parse({ "minions", "--mcp-port", "00080" }).error);
}
