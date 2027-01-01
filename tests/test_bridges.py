"""Unit & integration tests for python/aui_mcp.py, python/http_agent.py, and hello_counter.py."""
import http.server
import io
import json
import os
import socket
import sys
import tempfile
import threading
import unittest
from unittest import mock

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PY_ROOT = os.path.join(REPO_ROOT, "python")
SDK_ROOT = os.path.join(PY_ROOT, "mods")
for p in (PY_ROOT, SDK_ROOT):
    if p not in sys.path:
        sys.path.insert(0, p)

import aui_mcp  # noqa: E402
import http_agent  # noqa: E402


class MockUnixServer:
    def __init__(self, handler):
        self.tmpdir = tempfile.TemporaryDirectory()
        self.sock_path = os.path.join(self.tmpdir.name, "aui.sock")
        self.handler = handler
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.srv.bind(self.sock_path)
        self.srv.listen(8)
        self.stop = False
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self):
        self.srv.settimeout(0.1)
        while not self.stop:
            try:
                conn, _ = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with conn:
                data = conn.recv(65536).decode("utf-8", "replace").strip()
                if not data:
                    continue
                req = json.loads(data)
                reply = self.handler(req)
                if reply is not None:
                    conn.sendall((json.dumps(reply) + "\n").encode("utf-8"))

    def close(self):
        self.stop = True
        try:
            self.srv.close()
        except OSError:
            pass
        self.thread.join(timeout=1.0)
        self.tmpdir.cleanup()


class TestAuiMcp(unittest.TestCase):
    def test_aui_call_without_socket_raises(self):
        with mock.patch.object(aui_mcp, "SOCKET_PATH", ""):
            with self.assertRaises(RuntimeError):
                aui_mcp.aui_call("registry.list")

    def test_aui_call_and_list_tools_and_main(self):
        def handler(req):
            if req["method"] == "registry.list":
                return {
                    "ok": True,
                    "result": {
                        "operations": [
                            {"name": "mod.list", "description": "List mods", "inputSchema": {"type": "object"}, "readOnly": True},
                            {"name": "ui.fail", "description": "Always fails", "inputSchema": {"type": "object"}, "readOnly": False},
                        ]
                    },
                }
            if req["method"] == "mod.list":
                return {"ok": True, "result": {"mods": []}}
            if req["method"] == "ui.fail":
                return {"ok": False, "error": "boom"}
            return {"ok": False, "error": "unknown"}

        srv = MockUnixServer(handler)
        try:
            with mock.patch.object(aui_mcp, "SOCKET_PATH", srv.sock_path), \
                 mock.patch.object(aui_mcp, "MCP_MODE", "full"):
                tools = aui_mcp.list_tools()
                self.assertEqual([t["name"] for t in tools], ["mod_list", "ui_fail"])
                self.assertTrue(tools[0]["annotations"]["readOnlyHint"])

                with self.assertRaises(RuntimeError):
                    aui_mcp.aui_call("ui.fail")

                # Exercise JSON-RPC main loop across all methods & edge cases
                stdin_lines = [
                    "\n",
                    "not json\n",
                    json.dumps({"method": "notifications/initialized"}) + "\n",
                    json.dumps({"id": 1, "method": "initialize", "params": {"protocolVersion": "2024-11-05"}}) + "\n",
                    json.dumps({"id": 2, "method": "tools/list"}) + "\n",
                    json.dumps({"id": 3, "method": "tools/call", "params": {"name": "mod_list", "arguments": {}}}) + "\n",
                    json.dumps({"id": 4, "method": "tools/call", "params": {"name": "ui_fail", "arguments": {}}}) + "\n",
                    json.dumps({"id": 5, "method": "ping"}) + "\n",
                    json.dumps({"id": 6, "method": "no.such.method"}) + "\n",
                ]
                out_buf = io.StringIO()
                with mock.patch.object(sys, "stdin", io.StringIO("".join(stdin_lines))), \
                     mock.patch.object(sys, "stdout", out_buf):
                    aui_mcp.main()
                replies = [json.loads(line) for line in out_buf.getvalue().splitlines()]
                by_id = {r["id"]: r for r in replies}
                self.assertEqual(by_id[1]["result"]["protocolVersion"], "2024-11-05")
                self.assertEqual(len(by_id[2]["result"]["tools"]), 2)
                self.assertFalse(by_id[3]["result"]["isError"])
                self.assertTrue(by_id[4]["result"]["isError"])
                self.assertEqual(by_id[5]["result"], {})
                self.assertEqual(by_id[6]["error"]["code"], -32601)

                # Exercise tools/call when tool_map is empty (auto-loads list_tools)
                out_buf2 = io.StringIO()
                call_only = json.dumps({"id": 10, "method": "tools/call", "params": {"name": "mod_list", "arguments": {}}}) + "\n"
                with mock.patch.object(sys, "stdin", io.StringIO(call_only)), \
                     mock.patch.object(sys, "stdout", out_buf2):
                    aui_mcp.main()
                r10 = json.loads(out_buf2.getvalue().strip())
                self.assertFalse(r10["result"]["isError"])
        finally:
            srv.close()

    def test_empty_socket_response_and_list_tools_error(self):
        srv = MockUnixServer(lambda req: None)
        try:
            with mock.patch.object(aui_mcp, "SOCKET_PATH", srv.sock_path):
                with self.assertRaises(RuntimeError):
                    aui_mcp.aui_call("registry.list")
            with mock.patch.object(aui_mcp, "SOCKET_PATH", "/tmp/nonexistent-aui-test.sock"), \
                 mock.patch.object(aui_mcp, "MCP_MODE", "full"):
                out_buf = io.StringIO()
                lines = [
                    json.dumps({"id": 1, "method": "tools/list"}) + "\n",
                    json.dumps({"id": 2, "method": "tools/call", "params": {"name": "mod_list"}}) + "\n",
                ]
                with mock.patch.object(sys, "stdin", io.StringIO("".join(lines))), \
                     mock.patch.object(sys, "stdout", out_buf):
                    aui_mcp.main()
                replies = [json.loads(l) for l in out_buf.getvalue().splitlines()]
                self.assertIn("error", replies[0])
                self.assertTrue(replies[1]["result"]["isError"])
        finally:
            srv.close()

    def test_compact_ptc_mode(self):
        def handler(req):
            if req["method"] == "registry.list":
                return {
                    "ok": True,
                    "result": {
                        "operations": [
                            {"name": "mod.list", "description": "List mods", "inputSchema": {"type": "object"}, "readOnly": True},
                            {"name": "ui.click_label", "description": "Click widget by label", "inputSchema": {"type": "object"}, "readOnly": False},
                        ]
                    },
                }
            if req["method"] == "mod.list":
                return {"ok": True, "result": {"mods": ["a", "b"]}}
            if req["method"] == "ui.click_label":
                return {"ok": True, "result": {"clicked": req["params"].get("label")}}
            return {"ok": False, "error": "unknown"}

        srv = MockUnixServer(handler)
        try:
            with mock.patch.object(aui_mcp, "SOCKET_PATH", srv.sock_path), \
                 mock.patch.object(aui_mcp, "MCP_MODE", "compact"):
                lines = [
                    json.dumps({"id": 1, "method": "tools/list"}) + "\n",
                    json.dumps({"id": 2, "method": "tools/call", "params": {"name": "aui_search", "arguments": {"query": "click"}}}) + "\n",
                    json.dumps({"id": 3, "method": "tools/call", "params": {"name": "aui_exec", "arguments": {"code": "mods = aui('mod.list')['mods']\nclk = aui('ui.click_label', label='Save')\nresult = {'count': len(mods), 'clicked': clk['clicked']}"}}}) + "\n",
                    json.dumps({"id": 4, "method": "tools/call", "params": {"name": "aui_call", "arguments": {"method": "mod.list", "params": {}}}}) + "\n",
                ]
                out_buf = io.StringIO()
                with mock.patch.object(sys, "stdin", io.StringIO("".join(lines))), \
                     mock.patch.object(sys, "stdout", out_buf):
                    aui_mcp.main()
                by_id = {r["id"]: r for r in (json.loads(l) for l in out_buf.getvalue().splitlines())}
                tool_names = [t["name"] for t in by_id[1]["result"]["tools"]]
                self.assertEqual(tool_names, ["aui_search", "aui_exec", "aui_call"])
                search_res = json.loads(by_id[2]["result"]["content"][0]["text"])
                self.assertEqual([o["name"] for o in search_res], ["ui.click_label"])
                exec_res = json.loads(by_id[3]["result"]["content"][0]["text"])
                self.assertEqual(exec_res, {"count": 2, "clicked": "Save"})
                self.assertFalse(by_id[4]["result"]["isError"])
        finally:
            srv.close()


class _MockOpenAIHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length).decode("utf-8"))
        if "/error" in self.path:
            self.send_response(500)
            self.end_headers()
            self.wfile.write(b"server error")
            return
        reply = {
            "choices": [
                {"message": {"content": "pong:" + body["messages"][-1]["content"]}, "finish_reason": "stop"}
            ]
        }
        raw = json.dumps(reply).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)


class TestHttpAgent(unittest.TestCase):
    def test_http_agent_flow(self):
        server = http.server.HTTPServer(("127.0.0.1", 0), _MockOpenAIHandler)
        port = server.server_address[1]
        t = threading.Thread(target=server.serve_forever, daemon=True)
        t.start()
        try:
            lines = [
                "\n",
                "{bad json\n",
                json.dumps({"type": "prompt", "text": "before init"}) + "\n",
                json.dumps({"type": "init", "endpoint": f"http://127.0.0.1:{port}/v1", "apiKey": "k", "model": "m1"}) + "\n",
                json.dumps({"type": "model", "model": "m2"}) + "\n",
                json.dumps({"type": "prompt", "text": "hi"}) + "\n",
                json.dumps({"type": "init", "endpoint": f"http://127.0.0.1:{port}/error/chat/completions"}) + "\n",
                json.dumps({"type": "prompt", "text": "fail"}) + "\n",
                json.dumps({"type": "init", "endpoint": "http://127.0.0.1:1/v1"}) + "\n",
                json.dumps({"type": "prompt", "text": "connfail"}) + "\n",
            ]
            out_buf = io.StringIO()
            with mock.patch.object(sys, "stdin", io.StringIO("".join(lines))), \
                 mock.patch.object(sys, "stdout", out_buf):
                http_agent.main()
            events = [json.loads(l) for l in out_buf.getvalue().splitlines()]
            kinds = [e["kind"] for e in events]
            self.assertEqual(events[0]["kind"], "error")
            self.assertIn("text", kinds)
            self.assertIn("done", kinds)
            self.assertTrue(any(e["kind"] == "text" and e["text"] == "pong:hi" for e in events))
            self.assertTrue(any(e["kind"] == "error" and "HTTP 500" in e["text"] for e in events))
        finally:
            server.shutdown()
            server.server_close()


class TestHelloCounterExample(unittest.TestCase):
    def test_hello_counter_mod(self):
        import importlib
        import test_aui_sdk  # registers stub _aui

        stub = test_aui_sdk.stub
        stub.calls.clear()
        mod = importlib.import_module("examples.hello_counter")
        importlib.reload(mod)
        mod.draw()
        # Verify button clicks increment and reset
        self.assertGreaterEqual(mod.aui.state["clicks"], 0)
        # First stub returns True for both Add and Reset, exercising both branches
        self.assertEqual(mod.aui.state["clicks"], 0)


if __name__ == "__main__":
    unittest.main()
