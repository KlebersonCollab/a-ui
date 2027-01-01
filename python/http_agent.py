#!/usr/bin/env python3
"""OpenAI-compatible HTTP bridge for A-UI (9Router, Ollama, OpenRouter, vLLM, etc.).

Reads JSON lines from stdin:
  {"type": "init", "endpoint": "http://localhost:11434/v1", "apiKey": "", "model": "llama3"}
  {"type": "prompt", "text": "hello"}
  {"type": "model", "model": "gpt-4o-mini"}

Emits JSON lines on stdout:
  {"kind": "status", "text": "Connected to ..."}
  {"kind": "text", "text": "..."}
  {"kind": "done", "text": "end_turn"}
  {"kind": "error", "text": "..."}
"""
import json
import sys
import urllib.error
import urllib.request


def emit(kind, text=""):
    sys.stdout.write(json.dumps({"kind": kind, "text": text}) + "\n")
    sys.stdout.flush()


def main():
    endpoint = ""
    api_key = ""
    model = ""
    history = []

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except Exception:
            continue

        mtype = msg.get("type", "")
        if mtype == "init":
            endpoint = msg.get("endpoint", "").rstrip("/")
            api_key = msg.get("apiKey", "")
            model = msg.get("model", "")
            emit("status", f"HTTP ready ({endpoint or 'no endpoint'})")
        elif mtype == "model":
            model = msg.get("model", model)
            emit("status", f"HTTP model: {model}")
        elif mtype == "prompt":
            text = msg.get("text", "")
            if not endpoint:
                emit("error", "No HTTP endpoint configured.")
                continue
            history.append({"role": "user", "content": text})
            url = endpoint if endpoint.endswith("/chat/completions") else f"{endpoint}/chat/completions"
            body = json.dumps({"model": model, "messages": history, "stream": False}).encode("utf-8")
            headers = {"Content-Type": "application/json"}
            if api_key:
                headers["Authorization"] = f"Bearer {api_key}"
            req = urllib.request.Request(url, data=body, headers=headers, method="POST")
            try:
                with urllib.request.urlopen(req, timeout=120) as resp:
                    data = json.loads(resp.read().decode("utf-8", "replace"))
                choice = (data.get("choices") or [{}])[0]
                reply = (choice.get("message") or {}).get("content", "")
                history.append({"role": "assistant", "content": reply})
                if reply:
                    emit("text", reply)
                emit("done", choice.get("finish_reason", "stop"))
            except urllib.error.HTTPError as exc:
                emit("error", f"HTTP {exc.code}: {exc.read().decode('utf-8', 'replace')[:400]}")
            except Exception as exc:
                emit("error", str(exc))


if __name__ == "__main__":
    main()
