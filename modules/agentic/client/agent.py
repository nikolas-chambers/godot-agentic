#!/usr/bin/env python3
"""Start a Godot game and control it from the command line or an AI agent.

    agent.py start --path GAME [--size 1600x740] [--headless] [--godot ENGINE] [--scene res://a.tscn]
    agent.py COMMAND [name=value ...]      for example: agent.py find class=Label
    agent.py help                          all commands of the running game
    agent.py stop
    agent.py mcp                           serve the same commands as MCP tools

Values are JSON when they can be read as JSON, otherwise text. A lone value goes to the first parameter,
and "-" reads that parameter from standard input. Needs only Python 3.8 or newer.
"""
import json
import os
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import time


class Problem(Exception):
    pass


def session_file(game):
    return os.path.join(game, ".godot", "agent.json")


def find_game(start=None):
    """The folder with project.godot, from here upwards."""
    folder = os.path.abspath(start or os.environ.get("GODOT_AGENT_GAME") or ".")
    while not os.path.exists(os.path.join(folder, "project.godot")):
        parent = os.path.dirname(folder)
        if parent == folder:
            raise Problem("No project.godot here. Give the game folder with --path.")
        folder = parent
    return folder


class Game:
    """A connection to a running game."""

    def __init__(self, folder):
        self.folder = folder
        self.socket = None
        self.lines = None
        self.count = 0

    def connect(self):
        try:
            with open(session_file(self.folder)) as f:
                session = json.load(f)
        except OSError:
            raise Problem("The game is not running. Use start.")
        try:
            self.socket = socket.create_connection(("127.0.0.1", session["port"]), timeout=5)
        except OSError:
            raise Problem("The game has ended. Use start. Its output: " + session["log"])
        self.socket.settimeout(None)
        self.lines = self.socket.makefile("r", encoding="utf-8")
        self._send({"token": session["token"]})

    def _send(self, message):
        self.socket.sendall((json.dumps(message) + "\n").encode())
        line = self.lines.readline()
        if not line:
            raise Problem("The game ended while answering.")
        return json.loads(line)

    def ask(self, command, args):
        if self.socket is None:
            self.connect()
        self.count += 1
        try:
            return self._send({"id": self.count, "cmd": command, "args": args})
        except (OSError, Problem):
            self.socket = None
            raise

    def close(self):
        if self.socket is not None:
            self.socket.close()
            self.socket = None


def alive(pid):
    try:
        os.kill(pid, 0)
    except OSError:
        return False
    # A game that ended but was not collected yet does not count.
    try:
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return True


def start(folder, size=None, headless=False, engine=None, scene=None, extra=()):
    stop(folder)
    engine = engine or os.environ.get("GODOT") or shutil.which("godot")
    if not engine:
        raise Problem("Which Godot? Give --godot or set GODOT.")
    os.makedirs(os.path.join(folder, ".godot"), exist_ok=True)
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    token = secrets.token_hex(16)
    log = os.path.join(folder, ".godot", "agent.log")
    command = [engine, "--path", folder]
    if headless:
        command.append("--headless")
    if size:
        command += ["--windowed", "--resolution", size]
    command += list(extra)
    if scene:
        command.append(scene)
    if not headless and sys.platform.startswith("linux") and not os.environ.get("DISPLAY") and not os.environ.get("WAYLAND_DISPLAY"):
        if not shutil.which("xvfb-run"):
            raise Problem("There is no screen. Install xvfb, or use --headless and go without pictures.")
        command = ["xvfb-run", "-a", "-s", "-screen 0 %sx24" % (size or "1920x1080")] + command
    env = dict(os.environ, GODOT_AGENT_PORT=str(port), GODOT_AGENT_TOKEN=token, GODOT_AGENT_SIZE=size or "")
    with open(log, "w") as out:
        process = subprocess.Popen(command, stdout=out, stderr=out, stdin=subprocess.DEVNULL, env=env, start_new_session=True)
    # Only this user may read the token.
    with open(os.open(session_file(folder), os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
        json.dump({"port": port, "token": token, "pid": process.pid, "log": log}, f)
    begin = time.time()
    while time.time() - begin < 120:
        if process.poll() is not None:
            with open(log) as f:
                raise Problem("The game did not start:\n" + "".join(f.readlines()[-20:]))
        game = Game(folder)
        try:
            game.connect()
            # The first scene is there once the game answers after a few frames.
            game.ask("wait", {"frames": 3})
            errors = game.ask("log", {}).get("result")
            game.close()
            return {"started": folder, "seconds": round(time.time() - begin, 1), "log": log, "errors": errors}
        except Problem:
            time.sleep(0.1)
    raise Problem("The game did not answer in two minutes. Its output: " + log)


def stop(folder):
    try:
        with open(session_file(folder)) as f:
            session = json.load(f)
    except (OSError, ValueError):
        return "It was not running."
    os.remove(session_file(folder))
    pid = session["pid"]
    if not alive(pid):
        return "It had ended already."
    # Make sure the number still belongs to our game.
    try:
        with open("/proc/%d/environ" % pid, "rb") as f:
            if session["token"].encode() not in f.read():
                return "It had ended already."
    except OSError:
        pass
    for sig in (signal.SIGTERM, getattr(signal, "SIGKILL", signal.SIGTERM)):
        try:
            os.killpg(pid, sig) if hasattr(os, "killpg") else os.kill(pid, sig)
        except OSError:
            break
        for _ in range(30):
            if not alive(pid):
                return "Stopped."
            time.sleep(0.1)
    return "Stopped."


def read_value(text):
    if text == "-":
        return sys.stdin.read()
    try:
        return json.loads(text)
    except ValueError:
        return text


def read_args(words, first):
    """name=value words. A lone value belongs to the first parameter."""
    args = {}
    for word in words:
        name, equals, value = word.partition("=")
        if equals and name.isidentifier() and not value.startswith("="):
            args[name] = value if name in ("code", "until", "text") and value != "-" else read_value(value)
        else:
            args[first] = word if word != "-" else sys.stdin.read()
    return args


FIRST = {"find": "class", "tree": "node", "get": "node", "api": "class", "eval": "code", "run": "code", "remove": "node",
         "save": "path", "open": "path", "reload": "path", "input": "tap", "wait": "frames", "look": "path", "check": "node",
         "log": "since", "add": "class", "set": "node", "call": "node"}


def send(game, command, args):
    if command == "look":
        args["path"] = os.path.abspath(args.get("path") or os.path.join(game.folder, ".godot", "look.png"))
    return game.ask(command, args)


# MCP: the same commands as tools, for programs that speak it over standard input and output.

START_TOOL = {
    "name": "start", "description": "Start the game, or start it again. Do this first.",
    "inputSchema": {"type": "object", "properties": {
        "path": {"type": "string", "description": "Folder with project.godot"},
        "size": {"type": "string", "description": "Window size such as 1600x740"},
        "headless": {"type": "boolean", "description": "Without pictures, faster"},
        "scene": {"type": "string"}}}}
STOP_TOOL = {"name": "stop", "description": "Stop the game.", "inputSchema": {"type": "object", "properties": {}}}


def schema(params):
    kinds = {"string": "string", "int": "integer", "float": "number", "bool": "boolean", "array": "array", "object": "object"}
    properties, required = {}, []
    for param in params.split():
        name, kind = param.split(":")
        if kind.endswith("?"):
            kind = kind[:-1]
        else:
            required.append(name)
        properties[name] = {"type": kinds[kind]} if kind in kinds else {}
        if kind == "array":
            properties[name]["items"] = {}
    return {"type": "object", "properties": properties, "required": required}


def mcp():
    import base64
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "commands.json")
    with open(here) as f:
        commands = json.load(f)
    tools = [START_TOOL, STOP_TOOL]
    for c in commands:
        tool = {"name": c["name"], "description": c["help"], "inputSchema": schema(c["params"])}
        if c["name"] == "look":
            # The picture itself is in the answer, so a path is not needed.
            tool["inputSchema"]["required"] = []
        tools.append(tool)
    game = None
    for line in sys.stdin:
        if not line.strip():
            continue
        request = json.loads(line)
        if "id" not in request:
            continue
        method, params = request.get("method"), request.get("params") or {}
        reply = {"jsonrpc": "2.0", "id": request["id"]}
        if method == "initialize":
            reply["result"] = {"protocolVersion": params.get("protocolVersion", "2025-06-18"), "capabilities": {"tools": {}},
                               "serverInfo": {"name": "godot-agentic", "version": "0.1"}}
        elif method == "ping":
            reply["result"] = {}
        elif method == "tools/list":
            reply["result"] = {"tools": tools}
        elif method == "tools/call":
            name, args = params.get("name"), dict(params.get("arguments") or {})
            content, bad = [], False
            try:
                if name == "start":
                    if game is not None:
                        game.close()
                    game = Game(find_game(args.get("path")))
                    answer = start(game.folder, args.get("size"), args.get("headless", False), scene=args.get("scene"))
                elif name == "stop":
                    answer = stop((game or Game(find_game())).folder)
                    game = None
                else:
                    game = game or Game(find_game())
                    answer = send(game, name, args)
                    bad = not answer.pop("ok")
                    answer.pop("id", None)
                    if name == "look" and not bad:
                        with open(args["path"], "rb") as f:
                            content.append({"type": "image", "mimeType": "image/png", "data": base64.b64encode(f.read()).decode()})
            except (Problem, OSError) as e:
                answer, bad = str(e), True
            content.append({"type": "text", "text": answer if isinstance(answer, str) else json.dumps(answer, ensure_ascii=False)})
            reply["result"] = {"content": content, "isError": bad}
        else:
            reply["error"] = {"code": -32601, "message": "No method " + str(method)}
        print(json.dumps(reply), flush=True)


def main(words):
    if not words or words[0] in ("-h", "--help"):
        print(__doc__.strip())
        return 0
    options, rest, extra = {}, [], []
    words = iter(words)
    for word in words:
        if word == "--":
            extra = list(words)
        elif word == "--headless":
            options["headless"] = True
        elif word in ("--path", "--size", "--godot", "--scene"):
            options[word[2:]] = next(words)
        else:
            rest.append(word)
    command, rest = rest[0], rest[1:]
    if command == "mcp":
        mcp()
        return 0
    folder = find_game(options.get("path"))
    if command == "start":
        answer = start(folder, options.get("size"), options.get("headless", False), options.get("godot"), options.get("scene"), extra)
        print(json.dumps(answer, indent=1, ensure_ascii=False))
        return 0
    if command == "stop":
        print(stop(folder))
        return 0
    game = Game(folder)
    answer = send(game, command, read_args(rest, FIRST.get(command, "node")))
    if answer.get("errors"):
        print("Errors from the game:", json.dumps(answer["errors"], indent=1, ensure_ascii=False), file=sys.stderr)
    if not answer["ok"]:
        print(answer["error"], file=sys.stderr)
        return 1
    if command == "help":
        for c in answer["result"]:
            print("%-7s %s\n        %s" % (c["name"], c["params"], c["help"]))
    else:
        result = answer["result"]
        print(result if isinstance(result, str) else json.dumps(result, indent=1, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Problem as e:
        print(e, file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        sys.exit(130)
