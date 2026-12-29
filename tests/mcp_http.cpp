#include "../CppProject/Mcp/McpHttp.hpp"

#include <cstdlib>
#include <iostream>
#include <random>
#include <string>

using namespace CppProject::McpHttp;

void check(bool ok, const char* message)
{
	if (!ok)
	{
		std::cerr << message << '\n';
		std::exit(1);
	}
}

int request(std::string_view data, std::string_view token = {})
{
	Request frame;
	return ParseRequest(data, 47321, frame, token);
}

int response(std::string_view data)
{
	Response frame;
	return ParseResponse(data, frame);
}

int main()
{
	const std::string prefix = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:47321\r\nContent-Type: application/json\r\n";
	const std::string body = R"({"jsonrpc":"2.0","id":1,"method":"ping"})";
	const std::string header = prefix + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
	const std::string full = header + body;

	Request req;
	for (size_t i = 0; i < full.size(); ++i)
		check(ParseRequest(std::string_view(full).substr(0, i), 47321, req) == 0, "request fragmentation");
	check(ParseRequest(full, 47321, req) == 200, "complete request");
	check(req.method == "POST" && req.path == "/mcp", "request line");
	check(req.bodyOffset == header.size() && req.bodyLength == body.size(), "request body offsets");

	check(request(prefix + "Content-Length: -1\r\n\r\n") == 400, "negative length");
	check(request(prefix + "Content-Length: +1\r\n\r\n") == 400, "signed length");
	check(request(prefix + "Content-Length: 12x\r\n\r\n") == 400, "invalid length");
	check(request(prefix + "Content-Length: 9999999999999999999999\r\n\r\n") == 400, "length overflow");
	check(request(prefix + "Content-Length: 8388609\r\n\r\n") == 400, "oversized body");
	check(request(prefix + "Content-Length: 0\r\nContent-Length: 1\r\n\r\n") == 400, "duplicate length");
	check(request(prefix + "Content-Length: 0\r\nTransfer-Encoding: chunked\r\n\r\n") == 400, "transfer encoding");
	check(request(prefix + "Content-Length: 0\r\nExpect: 100-continue\r\n\r\n") == 417, "expect continue");
	check(request(prefix + "\r\n") == 411, "missing length");
	check(request("POST /mcp HTTP/1.1\r\nHost: localhost:47321\r\nContent-Length: 0\r\n\r\n") == 415, "missing content type");
	check(request("POST /mcp HTTP/1.1\r\nHost: localhost:47321\r\nContent-Type: text/plain\r\nContent-Length: 0\r\n\r\n") == 415, "simple cross origin content");
	check(request(prefix + "Origin: https://example.net\r\nContent-Length: 0\r\n\r\n") == 403, "cross origin");
	check(request(prefix + "Origin: null\r\nContent-Length: 0\r\n\r\n") == 403, "null origin");
	check(request(prefix + "Origin: http://localhost:8080\r\nContent-Length: 0\r\n\r\n") == 403, "other local origin");
	check(request(prefix + "Origin: http://localhost:47321\r\nContent-Length: 0\r\n\r\n") == 200, "local origin");
	check(request("GET /health HTTP/1.1\r\nHost: attacker.example:47321\r\n\r\n") == 403, "rebound host");
	check(request("GET /health HTTP/1.1\r\nHost: localhost:47321@attacker.example\r\n\r\n") == 403, "invalid host");
	check(request("GET /health HTTP/1.1\r\nHost: localhost:47321\r\nHost: localhost:47321\r\n\r\n") == 403, "duplicate host");
	check(request("GET /health HTTP/1.1\r\nHost: localhost:47321\r\n\r\n") == 200, "health request");
	check(request("GET /health HTTP/1.1\r\n\r\n") == 400, "missing host");
	check(request("GET /health HTTP/1.1\r\nHost : localhost:47321\r\n\r\n") == 400, "invalid header name");
	check(request(prefix + " Content-Length: 0\r\n\r\n") == 400, "folded header");
	check(request(prefix + "Content-Length: 0\r\n\r\n" + full) == 400, "pipelined input");
	check(request(std::string(MaxHeaderBytes, 'a')) == 431, "unbounded incomplete header");
	check(request("GET /health HTTP/1.1\r\nHost: localhost:47321\r\nX: " + std::string(MaxHeaderBytes, 'a') + "\r\n\r\n") == 431, "unbounded complete header");

	const std::string token = "test-token_ABC-123.456";
	check(ValidToken(token), "valid bearer token");
	check(ValidToken("abcd+/=="), "valid bearer padding");
	for (std::string_view invalid : {"", "=", "a=b", "bad token", "bad\r\nheader"})
		check(!ValidToken(invalid), "invalid bearer token");
	check(request(full, token) == 401, "missing authorization");
	check(request(prefix + "Authorization: Bearer incorrect\r\nContent-Length: 0\r\n\r\n", token) == 401, "bad authorization");
	check(request(prefix + "Authorization: Basic " + token + "\r\nContent-Length: 0\r\n\r\n", token) == 401, "wrong authorization scheme");
	check(request(prefix + "Authorization: Bearer " + token + "\r\nContent-Length: 0\r\n\r\n", token) == 200, "valid authorization");
	check(request(prefix + "Authorization: bearer " + token + "\r\nContent-Length: 0\r\n\r\n", token) == 200, "case insensitive scheme");
	check(request(prefix + "Authorization: Bearer " + token + "\r\nAuthorization: Bearer " + token + "\r\nContent-Length: 0\r\n\r\n", token) == 400, "duplicate authorization");
	check(request(prefix + "Authorization: Bearer " + token + "\r\nOrigin: https://example.net\r\nContent-Length: 0\r\n\r\n", token) == 403, "origin remains protected with token");
	check(request("GET /health HTTP/1.1\r\nHost: localhost:47321\r\n\r\n", token) == 401, "health requires authorization");

	const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
	Response resp;
	for (size_t i = 0; i < reply.size(); ++i)
		check(ParseResponse(std::string_view(reply).substr(0, i), resp) == 0, "response fragmentation");
	check(ParseResponse(reply, resp) == 200 && resp.status == 200, "complete response");
	check(resp.bodyLength == body.size() && reply.substr(resp.bodyOffset) == body, "response body offsets");
	check(response("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nabc") == 0, "truncated response");
	check(response("HTTP/1.1 202 Accepted\r\nContent-Length: 0\r\n\r\n") == 200, "notification response");
	check(response("HTTP/1.1 204 No Content\r\n\r\n") == 200, "no content response");
	check(response("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nContent-Length: 1\r\n\r\n") == 400, "duplicate response length");
	check(response("HTTP/1.1 200 OK\r\nContent-Length: 999999999999\r\n\r\n") == 400, "oversized response");
	check(response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n") == 400, "unsupported response transfer encoding");
	check(response(reply + "junk") == 400, "overlong response");

	std::mt19937 rng(47321);
	for (int i = 0; i < 20000; ++i)
	{
		std::string mutated = i % 2 ? full : reply;
		for (unsigned n = 1 + rng() % 8; n; --n)
			mutated[rng() % mutated.size()] = char(rng());
		request(mutated);
		response(mutated);
	}
	std::cout << "mcp http framing checks passed\n";
}
