# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Juan Sánchez Jurado
"""The model server for the benchmark's runners: one that already runs (--url), or VCSIDE's helper (llama-server)
started with a model file (--model) the way the app starts it for a local model, and stopped at the end."""
import os, socket, subprocess, time, urllib.request

def add_arguments(parser):
    parser.add_argument("--url", help="an OpenAI-compatible server that already runs, e.g. http://127.0.0.1:8080/v1")
    parser.add_argument("--model", help="a .gguf file: start VCSIDE's helper with it instead of using --url")
    parser.add_argument("--helper", default=os.environ.get("VCSIDE_LLM_HELPER_PATH"),
                        help="llama-server to start (default: $VCSIDE_LLM_HELPER_PATH, or BUILD/llm-helper/bin/llama-server)")
    parser.add_argument("--context", type=int, default=16384, help="the context window given to the helper")
    parser.add_argument("--reasoning-budget", type=int, default=-1, help="the helper's thinking budget in tokens (-1: no limit)")

def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]

class Server:
    """with Server(args, build_dir) as url: ... (url ends in /v1)"""
    def __init__(self, args, build_dir):
        self.args, self.build_dir, self.process = args, build_dir, None

    def __enter__(self):
        args = self.args
        if args.url:
            return args.url.rstrip("/")
        if not args.model:
            raise SystemExit("give --url (a server that runs) or --model (a .gguf file for VCSIDE's helper)")
        helper = args.helper or os.path.join(self.build_dir, "llm-helper", "bin", "llama-server")
        if not os.path.isfile(helper):
            raise SystemExit(f"no llama-server at {helper}: give --helper or set VCSIDE_LLM_HELPER_PATH")
        port = free_port()
        command = [helper, "-m", args.model, "--host", "127.0.0.1", "--port", str(port), "-c", str(args.context), "-np", "1",
                   "-fa", "on", "-ctk", "q8_0", "-ctv", "q8_0", "--no-webui", "--no-warmup"]
        if args.reasoning_budget >= 0:
            command += ["--reasoning-budget", str(args.reasoning_budget)]
        self.process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(300):
            if self.process.poll() is not None:
                raise SystemExit("the helper stopped while loading the model")
            try:
                if urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=2).status == 200:
                    return f"http://127.0.0.1:{port}/v1"
            except Exception:
                time.sleep(1)
        self.__exit__(None, None, None)
        raise SystemExit("the helper did not load the model in five minutes")

    def __exit__(self, *problem):
        if self.process:
            self.process.terminate()
            try:
                self.process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.process.kill()
            self.process = None
        return False
