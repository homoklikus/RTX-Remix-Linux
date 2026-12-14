#!/usr/bin/env python3
"""Sprawdza REST API (Kit services :8011) i MCP (:18014) dzialajacej aplikacji."""

import json
import sys
import urllib.error
import urllib.request


def http_json(method, url, payload=None, headers=None, timeout=10):
    data = None
    hdrs = dict(headers or {})
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        hdrs.setdefault("Content-Type", "application/json")
    req = urllib.request.Request(url, data=data, headers=hdrs, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        body = resp.read().decode("utf-8", errors="replace")
        return resp.status, dict(resp.headers), body


def parse_mcp_body(body):
    body = body.strip()
    if not body:
        return None
    if body.startswith("{"):
        return json.loads(body)
    # Streamable HTTP SSE: collect data: lines.
    payloads = []
    for line in body.splitlines():
        if line.startswith("data:"):
            payloads.append(line[5:].strip())
    if payloads:
        return json.loads(payloads[-1])
    raise ValueError(f"Unexpected MCP response: {body[:200]}")


def main():
    ok = True
    try:
        status, _, body = http_json("GET", "http://127.0.0.1:8011/status")
        rest_status = body.strip().strip('"')
        print(f"REST status: http={status} body={rest_status!r}")
        if status != 200 or rest_status != "OK":
            ok = False
    except Exception as exc:  # noqa: BLE001
        print("REST status ERROR:", repr(exc))
        ok = False

    try:
        status, _, body = http_json("GET", "http://127.0.0.1:8011/openapi.json")
        spec = json.loads(body)
        paths = len(spec.get("paths", {}))
        print(f"REST openapi: http={status} paths={paths}")
        if status != 200 or paths < 35:
            ok = False
    except Exception as exc:  # noqa: BLE001
        print("REST openapi ERROR:", repr(exc))
        ok = False

    try:
        mcp_url = "http://127.0.0.1:18014/mcp/"
        headers = {"Accept": "application/json, text/event-stream"}
        status, resp_headers, body = http_json(
            "POST",
            mcp_url,
            {
                "jsonrpc": "2.0",
                "id": 1,
                "method": "initialize",
                "params": {
                    "protocolVersion": "2024-11-05",
                    "capabilities": {},
                    "clientInfo": {"name": "milestone-probe", "version": "1.0"},
                },
            },
            headers=headers,
        )
        msg = parse_mcp_body(body)
        server_info = (msg or {}).get("result", {}).get("serverInfo", {})
        session_id = resp_headers.get("Mcp-Session-Id") or resp_headers.get("mcp-session-id")
        print(f"MCP initialize: http={status} server={server_info.get('name')!r} version={server_info.get('version')!r} session={bool(session_id)}")
        if msg is None or "result" not in msg:
            ok = False

        session_headers = dict(headers)
        if session_id:
            session_headers["Mcp-Session-Id"] = session_id
        # Notifications/initialized is usually a no-op but send it for protocol compliance.
        try:
            http_json(
                "POST",
                mcp_url,
                {"jsonrpc": "2.0", "method": "notifications/initialized"},
                headers=session_headers,
            )
        except Exception:
            pass
        status, _, body = http_json(
            "POST",
            mcp_url,
            {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
            headers=session_headers,
        )
        msg = parse_mcp_body(body)
        tools = (msg or {}).get("result", {}).get("tools", [])
        print(f"MCP tools/list: http={status} tools={len(tools)}")
        if len(tools) < 30:
            ok = False
    except Exception as exc:  # noqa: BLE001
        print("MCP ERROR:", repr(exc))
        ok = False

    print("SERVICES PROBE PASS" if ok else "SERVICES PROBE FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
