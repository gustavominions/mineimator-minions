#pragma once

#include <cstdint>
#include <string_view>

namespace CppProject
{
	struct McpOptions
	{
		std::uint16_t port;
		bool enabled = true;
		bool stdio = false;
		const char* error = nullptr;
	};

	inline McpOptions ParseMcpOptions(int argc, const char* const* argv, std::uint16_t defaultPort)
	{
		McpOptions options{ defaultPort };
		for (int i = 1; i < argc; ++i)
		{
			std::string_view arg = argv[i];
			if (arg == "--mcp-stdio")
				options.stdio = true;
			else if (arg == "--no-mcp")
				options.enabled = false;
			else if (arg == "--mcp-port")
			{
				if (++i >= argc)
				{
					options.error = "--mcp-port requires a port";
					return options;
				}
				std::string_view value = argv[i];
				unsigned port = 0;
				for (char ch : value)
				{
					if (ch < '0' || ch > '9' || port > (65535u - unsigned(ch - '0')) / 10u)
					{
						options.error = "--mcp-port must be between 1 and 65535";
						return options;
					}
					port = port * 10u + unsigned(ch - '0');
				}
				if (!port)
				{
					options.error = "--mcp-port must be between 1 and 65535";
					return options;
				}
				options.port = std::uint16_t(port);
			}
		}
		return options;
	}
}
