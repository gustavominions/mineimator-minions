#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace CppProject::McpHttp
{
	constexpr size_t MaxHeaderBytes = 16 * 1024;
	constexpr size_t MaxBodyBytes = 8 * 1024 * 1024;
	constexpr size_t MaxReplyBytes = 128 * 1024 * 1024;

	struct Request
	{
		std::string method;
		std::string path;
		size_t bodyOffset = 0;
		size_t bodyLength = 0;
	};

	struct Response
	{
		int status = 0;
		size_t bodyOffset = 0;
		size_t bodyLength = 0;
	};

	inline char Lower(char c)
	{
		return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
	}

	inline bool EqualCI(std::string_view a, std::string_view b)
	{
		if (a.size() != b.size())
			return false;
		for (size_t i = 0; i < a.size(); ++i)
			if (Lower(a[i]) != Lower(b[i]))
				return false;
		return true;
	}

	inline std::string_view Trim(std::string_view value)
	{
		while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
			value.remove_prefix(1);
		while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
			value.remove_suffix(1);
		return value;
	}

	inline bool IsToken(char c)
	{
		return (c >= '0' && c <= '9') || (Lower(c) >= 'a' && Lower(c) <= 'z') ||
			std::string_view("!#$%&'*+-.^`|_~").find(c) != std::string_view::npos;
	}

	inline bool ParseLength(std::string_view s, size_t limit, size_t& value)
	{
		if (s.empty())
			return false;
		value = 0;
		for (char c : s)
		{
			if (c < '0' || c > '9' || value > (limit - size_t(c - '0')) / 10)
				return false;
			value = value * 10 + size_t(c - '0');
		}
		return true;
	}

	inline bool IsLoopbackAuthority(std::string_view value, uint16_t port)
	{
		size_t colon = value.find(':');
		std::string_view host = value.substr(0, colon);
		if (!EqualCI(host, "localhost") && host != "127.0.0.1")
			return false;
		if (colon == std::string_view::npos)
			return port == 80;
		size_t parsed = 0;
		return ParseLength(value.substr(colon + 1), 65535, parsed) && parsed == port;
	}

	inline bool IsLoopbackOrigin(std::string_view value, uint16_t port)
	{
		constexpr std::string_view prefix = "http://";
		return value.substr(0, prefix.size()) == prefix &&
			IsLoopbackAuthority(value.substr(prefix.size()), port);
	}

	inline bool Header(std::string_view line, std::string_view& name, std::string_view& value)
	{
		size_t colon = line.find(':');
		if (colon == 0 || colon == std::string_view::npos)
			return false;
		name = line.substr(0, colon);
		for (char c : name)
			if (!IsToken(c))
				return false;
		value = Trim(line.substr(colon + 1));
		for (unsigned char c : value)
			if ((c < 32 && c != '\t') || c == 127)
				return false;
		return true;
	}

	inline bool ValidToken(std::string_view token)
	{
		if (token.empty())
			return false;
		bool padding = false;
		for (char c : token)
		{
			if (c == '=')
				padding = true;
			else if (padding || !((c >= '0' && c <= '9') || (Lower(c) >= 'a' && Lower(c) <= 'z') ||
				std::string_view("-._~+/").find(c) != std::string_view::npos))
				return false;
		}
		return token.front() != '=';
	}

	inline bool BearerMatches(std::string_view value, std::string_view token)
	{
		size_t space = value.find(' ');
		if (space == std::string_view::npos || !EqualCI(value.substr(0, space), "Bearer"))
			return false;
		value = Trim(value.substr(space + 1));
		if (value.size() != token.size())
			return false;
		unsigned char diff = 0;
		for (size_t i = 0; i < value.size(); ++i)
			diff |= static_cast<unsigned char>(value[i] ^ token[i]);
		return diff == 0;
	}

	inline int ParseRequest(std::string_view data, uint16_t port, Request& request, std::string_view token = {})
	{
		if (!request.bodyOffset)
		{
			size_t end = data.find("\r\n\r\n");
			if (end == std::string_view::npos)
				return data.size() >= MaxHeaderBytes ? 431 : 0;
			if (end + 4 > MaxHeaderBytes)
				return 431;

			size_t pos = data.find("\r\n");
			std::string_view line = data.substr(0, pos);
			size_t first = line.find(' ');
			size_t second = first == std::string_view::npos ? first : line.find(' ', first + 1);
			if (first == std::string_view::npos || second == std::string_view::npos ||
				first == 0 || second == first + 1)
				return 400;
			std::string_view version = line.substr(second + 1);
			if (version != "HTTP/1.1" && version != "HTTP/1.0")
				return 400;
			for (char c : line.substr(0, first))
				if (!IsToken(c))
					return 400;
			std::string_view path = line.substr(first + 1, second - first - 1);
			if (path.front() != '/')
				return 400;
			for (unsigned char c : path)
				if (c <= 32 || c == 127)
					return 400;
			request.method = line.substr(0, first);
			request.path = path;

			bool host = false, origin = false, length = false, type = false, authorization = false;
			bool authorized = token.empty();
			for (pos += 2; pos < end; )
			{
				size_t next = data.find("\r\n", pos);
				std::string_view name, value;
				if (!Header(data.substr(pos, next - pos), name, value))
					return 400;
				pos = next + 2;
				if (EqualCI(name, "host"))
				{
					if (host || !IsLoopbackAuthority(value, port))
						return 403;
					host = true;
				}
				else if (EqualCI(name, "origin"))
				{
					if (origin || !IsLoopbackOrigin(value, port))
						return 403;
					origin = true;
				}
				else if (EqualCI(name, "authorization"))
				{
					if (authorization)
						return 400;
					authorization = true;
					authorized = token.empty() || BearerMatches(value, token);
				}
				else if (EqualCI(name, "content-length"))
				{
					if (length || !ParseLength(value, MaxBodyBytes, request.bodyLength))
						return 400;
					length = true;
				}
				else if (EqualCI(name, "transfer-encoding"))
					return 400;
				else if (EqualCI(name, "expect"))
					return 417;
				else if (EqualCI(name, "content-type"))
				{
					if (type)
						return 400;
					type = true;
					if (request.method == "POST" &&
						!EqualCI(Trim(value.substr(0, value.find(';'))), "application/json"))
						return 415;
				}
			}
			if (!host)
				return 400;
			if (!authorized)
				return 401;
			if (request.method == "POST")
			{
				if (!length)
					return 411;
				if (!type)
					return 415;
			}
			request.bodyOffset = end + 4;
		}
		size_t total = request.bodyOffset + request.bodyLength;
		if (data.size() > total)
			return 400;
		return data.size() == total ? 200 : 0;
	}

	inline int ParseResponse(std::string_view data, Response& response)
	{
		if (!response.bodyOffset)
		{
			size_t end = data.find("\r\n\r\n");
			if (end == std::string_view::npos)
				return data.size() >= MaxHeaderBytes ? 400 : 0;
			if (end + 4 > MaxHeaderBytes)
				return 400;
			size_t pos = data.find("\r\n");
			std::string_view line = data.substr(0, pos);
			if (line.size() < 12 ||
				(line.substr(0, 9) != "HTTP/1.1 " && line.substr(0, 9) != "HTTP/1.0 "))
				return 400;
			size_t code = 0;
			if (!ParseLength(line.substr(9, 3), 999, code) || code < 100 ||
				(line.size() > 12 && line[12] != ' '))
				return 400;
			response.status = int(code);
			bool length = false;
			for (pos += 2; pos < end; )
			{
				size_t next = data.find("\r\n", pos);
				std::string_view name, value;
				if (!Header(data.substr(pos, next - pos), name, value))
					return 400;
				pos = next + 2;
				if (EqualCI(name, "content-length"))
				{
					if (length || !ParseLength(value, MaxReplyBytes, response.bodyLength))
						return 400;
					length = true;
				}
				else if (EqualCI(name, "transfer-encoding"))
					return 400;
			}
			if (!length && response.status != 204)
				return 400;
			response.bodyOffset = end + 4;
		}
		size_t total = response.bodyOffset + response.bodyLength;
		if (data.size() > total)
			return 400;
		return data.size() == total ? 200 : 0;
	}
}
