# Agentic module

Lets an AI agent look into and control a running game: find nodes, read and change them, play, take pictures, and check for mistakes.

```sh
export GODOT=/path/to/godot
agent.py start --path my_game --size 1600x740
agent.py find class=Button visible=true
agent.py input tap=Play
agent.py look node=Player
agent.py check
agent.py stop
```

`client/agent.py` needs only Python. `agent.py help` lists all commands.

**With MCP:** let your AI program run `python3 modules/agentic/client/agent.py mcp`. It offers the same commands as tools, and pictures come back inside the answer.

## Good to know

- Replies carry every new error and warning of the game, so nothing fails in silence.
- `set`, `add` and `remove` can be undone. `save` writes a scene file.
- `reload` swaps a changed script into the running game and keeps its state.
- `check` finds text outside its box, things off screen, missing pictures and models, and overlapping buttons. `check node=X` tells why X cannot be seen. `check scripts=true` tests every script.

## Safety

The module does nothing unless `GODOT_AGENT_PORT` and `GODOT_AGENT_TOKEN` are set, which `agent.py start` does.
It listens on this computer only, asks for the token, and is left out of release builds.
Whoever has the token can run any code in the game.

## Working on it

- `agent_server.cpp`: `COMMANDS` is the one list of commands. `help`, the command line and MCP are made from it.
- After changing it, update `client/commands.json`; the test compares them.
- `GODOT=... python3 client/test_agent.py [--pictures]` runs the tests.
