import argparse
import json
import os

import anyio
import httpx
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from mcp.client.streamable_http import streamable_http_client
from mcp.shared.exceptions import McpError


async def expect_error(call, code):
    try:
        await call
    except McpError as error:
        assert error.error.code == code, error.error
    else:
        raise AssertionError(f"expected rpc error {code}")


async def check_session(read, write):
    async with ClientSession(read, write) as session:
        info = await session.initialize()
        assert info.protocolVersion == "2025-03-26", info
        assert info.capabilities.tools is not None and info.capabilities.resources is not None
        tools = (await session.list_tools()).tools
        assert tools and len({tool.name for tool in tools}) == len(tools)
        for tool in tools:
            assert tool.inputSchema["type"] == "object", tool.name
            for prop in tool.inputSchema.get("properties", {}).values():
                if prop.get("type") == "array":
                    assert "items" in prop, tool.name
        assert not (await session.list_resource_templates()).resourceTemplates
        resources = (await session.list_resources()).resources
        state = next(r for r in resources if str(r.uri) == "mineimator://state")
        content = (await session.read_resource(state.uri)).contents
        assert isinstance(json.loads(content[0].text), dict)
        result = await session.call_tool("get_app_state")
        assert not result.isError and isinstance(json.loads(result.content[0].text), dict)
        await session.send_ping()
        await expect_error(session.list_tools(cursor="invalid-cursor"), -32602)
        await expect_error(session.list_resources(cursor="invalid-cursor"), -32602)
        await expect_error(session.list_resource_templates(cursor="invalid-cursor"), -32602)
        await expect_error(session.call_tool("unknown-tool"), -32602)
        await expect_error(session.read_resource("mineimator://unknown"), -32002)


async def main(args):
    token = os.environ.get("MINEIMATOR_MCP_TOKEN")
    headers = {"Authorization": f"Bearer {token}"} if token else {}
    url = f"http://127.0.0.1:{args.port}"
    async with httpx.AsyncClient(trust_env=False, headers=headers) as client:
        assert (await client.get(url + "/health")).status_code == 200
        async with streamable_http_client(url + "/mcp", http_client=client) as (read, write, _):
            await check_session(read, write)
    if token:
        async with httpx.AsyncClient(trust_env=False) as client:
            reply = await client.get(url + "/health")
            assert reply.status_code == 401 and "Bearer" in reply.headers["WWW-Authenticate"]
        async with httpx.AsyncClient(trust_env=False, headers={"Authorization": "Bearer wrong"}) as client:
            assert (await client.get(url + "/health")).status_code == 401
    if args.executable:
        env = {"MINEIMATOR_MCP_TOKEN": token} if token else None
        args = StdioServerParameters(
            command=args.executable, args=["--mcp-stdio", "--mcp-port", str(args.port)], env=env
        )
        async with stdio_client(args) as (read, write):
            await check_session(read, write)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=47321)
    parser.add_argument("--executable")
    anyio.run(main, parser.parse_args())
