"""Relay one bench diagnostic request to a model on this workstation."""

import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import unicodedata
from urllib.error import URLError
from urllib.request import ProxyHandler, Request, build_opener


LOCAL_MODEL = build_opener(ProxyHandler({}))
DEFAULT_UPSTREAMS = {
    "ollama": "http://127.0.0.1:11434/api/generate",
    "openai": "http://127.0.0.1:8080/v1/chat/completions",
}


def generate_reply(api, upstream, model, prompt):
    payload = {"model": model, "stream": False}
    if api == "ollama":
        payload.update(prompt=prompt, options={"temperature": 0, "num_predict": 80})
    else:
        payload.update(
            messages=[{"role": "user", "content": prompt}],
            temperature=0,
            max_tokens=80,
        )
    request = Request(
        upstream,
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"},
    )
    with LOCAL_MODEL.open(request, timeout=55) as model_reply:
        reply = json.loads(model_reply.read(65536))
    return reply["response"] if api == "ollama" else reply["choices"][0]["message"]["content"]


class DiagnosticsHandler(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(5)

    def do_POST(self):
        if self.path != "/diagnostics":
            self.send_error(404)
            return
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 2048:
                raise ValueError("invalid request size")
            raw = self.rfile.read(size)
            if len(raw) != size:
                raise ValueError("partial request")
            prompt = raw.decode("ascii")
        except (ValueError, TimeoutError):
            self.send_error(400)
            return

        try:
            text = generate_reply(self.server.api, self.server.upstream, self.server.model, prompt)
            if not isinstance(text, str):
                raise ValueError("model response is not text")
            text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
            result = " ".join(text.split())[:900].encode()
            if not result:
                raise ValueError("empty model response")
        except (URLError, OSError, ValueError, KeyError, TypeError, IndexError):
            self.send_error(502, "Local model unavailable")
            return

        self.send_response(200)
        self.send_header("Content-Type", "text/plain; charset=us-ascii")
        self.send_header("Content-Length", str(len(result)))
        self.end_headers()
        try:
            self.wfile.write(result)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="127.0.0.1", help="workstation bench-LAN IPv4 address")
    parser.add_argument("--port", type=int, default=8787)
    parser.add_argument("--api", choices=DEFAULT_UPSTREAMS, default="ollama")
    parser.add_argument("--upstream", help="full local model endpoint URL")
    parser.add_argument("--model", required=True, help="the model tag or ID reported by the server")
    args = parser.parse_args()
    with HTTPServer((args.bind, args.port), DiagnosticsHandler) as server:
        server.model = args.model
        server.api = args.api
        server.upstream = args.upstream or DEFAULT_UPSTREAMS[args.api]
        print(f"Foresight Q8 diagnostics on {args.bind}:{args.port} using {args.model}", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()
