import json
import socket
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def request(method, id=None):
    msg = {"jsonrpc": "2.0", "method": method}
    if id is not None:
        msg["id"] = id
    return msg


def reply(id):
    return {"jsonrpc": "2.0", "id": id, "result": {"ok": True}}


class Server(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self):
        assert self.path == "/mcp"
        assert "application/json" in self.headers["Accept"]
        assert self.headers.get_content_type() == "application/json"
        msg = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        status = 200
        truncated = False
        if isinstance(msg, list):
            replies = [reply(item["id"]) for item in msg if "id" in item]
            method = msg[0]["method"]
            if method == "batch-missing":
                replies.pop()
            elif method == "batch-extra":
                replies.append(reply("extra"))
            elif method == "batch-dupe":
                replies[-1] = replies[0]
            elif method == "batch-reordered":
                replies.reverse()
            body = json.dumps(replies).encode()
        elif "id" not in msg:
            status, body = 202, b""
        elif msg["method"] == "invalid":
            body = b'{"invalid":'
        elif msg["method"] == "wrong-id":
            body = json.dumps(reply("different")).encode()
        elif msg["method"] == "unexpected-batch":
            body = json.dumps([reply(msg["id"])]).encode()
        elif msg["method"] == "http-error":
            status, body = 500, b""
        else:
            truncated = msg["method"] == "truncated"
            body = json.dumps(reply(msg["id"])).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body) + (4 if truncated else 0)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
        self.close_connection = True

    def log_message(self, *_):
        pass


def run(port, requests):
    proc = subprocess.run(
        [sys.argv[1], "--mcp-stdio", "--mcp-port", str(port)],
        input="".join(json.dumps(msg) + "\n" for msg in requests),
        text=True, capture_output=True, timeout=20, check=True,
    )
    return [json.loads(line) for line in proc.stdout.splitlines() if line]


def check_error(response, id):
    assert response["jsonrpc"] == "2.0", response
    assert response["id"] == id, response
    assert response["error"]["code"] == -32001, response
    assert "result" not in response, response


def main():
    with ThreadingHTTPServer(("127.0.0.1", 0), Server) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            batch = [request("ping", 8), request("notifications/initialized"), request("ping", "nine")]
            responses = run(server.server_port, [
                request("ping", 1),
                request("notifications/initialized"),
                request("ping", "two"),
                request("truncated", 3),
                request("invalid", "four"),
                request("http-error", 5),
                request("wrong-id", 6),
                batch,
            ])
            assert len(responses) == 7, responses
            assert responses[:2] == [reply(1), reply("two")], responses
            for response, id in zip(responses[2:6], [3, "four", 5, 6]):
                check_error(response, id)
            assert responses[6] == [reply(8), reply("nine")], responses

            batch_methods = ["batch-missing", "batch-extra", "batch-dupe", "batch-reordered"]
            checks = [request("unexpected-batch", 10)]
            checks.extend([
                [request(method, 11), request("notifications/initialized"), request("ping", "twelve")]
                for method in batch_methods
            ])
            responses = run(server.server_port, checks)
            assert len(responses) == 5, responses
            check_error(responses[0], 10)
            for response in responses[1:4]:
                assert len(response) == 2, response
                by_id = {item["id"]: item for item in response}
                check_error(by_id[11], 11)
                check_error(by_id["twelve"], "twelve")
            assert responses[4] == [reply("twelve"), reply(11)], responses
        finally:
            server.shutdown()
            thread.join()

    with socket.socket() as closed_port:
        closed_port.bind(("127.0.0.1", 0))
        responses = run(closed_port.getsockname()[1], [
            request("notifications/initialized"), request("ping", "offline"),
        ])
        assert len(responses) == 1, responses
        check_error(responses[0], "offline")


if __name__ == "__main__":
    main()
