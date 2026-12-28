# godot-agentic

**A game engine that AI can use as well as you can.**

AI is good at writing game code, but it works blind: it cannot see the game, play it, or notice that a button is off the screen.
godot-agentic gives it eyes and hands. It can start your game, look at it, play it, change it while it runs, and check its own work.

Free and open source, MIT licensed. Built on Godot 4.8, so Godot 4 projects, tutorials and add-ons still apply.

## What AI can do with it

| It can | How |
|---|---|
| **Find** | Any part of the running game by name, type or text, and where it is on the screen |
| **Change** | Any property, add or remove parts, undo, and save the result as a scene |
| **Play** | Tap, drag, press keys, type, and wait until something happens |
| **Look** | Take a picture of the screen, or of one part of it |
| **Check** | Text outside its box, things off the screen, missing pictures and models, overlapping buttons, broken scripts |
| **Ask why** | Why something cannot be seen |
| **Swap code** | Load a changed script into the running game without starting over |

Every answer also carries new errors from the game, so nothing fails in silence.

## Try it

You need Python 3 and the engine, built [the same way as Godot](https://docs.godotengine.org/en/latest/engine_details/development/compiling).

```sh
export GODOT=/path/to/the/engine
alias agent="python3 $PWD/modules/agentic/client/agent.py"

agent start --path my_game
agent find class=Button
agent input tap=Play
agent look
agent check
agent stop
```

**For AI programs that use MCP:** have them run `python3 modules/agentic/client/agent.py mcp`.

All commands, and how it is kept safe: [modules/agentic](modules/agentic/README.md).

## What comes next

1. Pictures without a window or a screen
2. More checks: characters stuck or sunk into the ground, hands that miss their weapon, slow moments
3. Pause, step, record, and replay a game exactly
4. A starter project with a guide for AI agents
5. Demo games in many genres, with one free set of art

## Credits

**[Godot Engine](https://godotengine.org)** is the engine under all of this, made by Juan Linietsky, Ariel Manzur and
[thousands of contributors](AUTHORS.md). If you like this project, [support Godot](https://fund.godotengine.org).
godot-agentic is a separate project, not affiliated with or endorsed by the Godot Foundation.

These projects gave us ideas. Thank you:

| Project | Idea |
|---|---|
| [gai](https://github.com/jerryshell/gai) | window-free drawing, strict checks, cheapest test for a change |
| [Godot Agent Engine](https://github.com/shaobin1991/godot-agent-engine) | exact stepping, input snapshots, safe resource changes |
| [Solers](https://github.com/brandlll-lee/SolersEngine) | checkpoints and receipts for AI changes |
| [GDatp](https://github.com/nujanAgent/gdatp) | AI working in the Android editor |
| [godot-offscreen](https://github.com/TheMarco/godot-offscreen) | testing without stealing the screen |
| [Godot AI](https://github.com/hi-godot/godot-ai) | grouped tools, checking what the camera frames |
| [Beckett](https://github.com/beckettlab/beckett-godot-mcp) | why an object is not visible, checks before saving, session undo |
| [Open Godot MCP](https://github.com/masteryee-labs/Open-Godot-MCP) | step until something happens, online game tests, small replies |
| [godot-mcp (Coding-Solo)](https://github.com/Coding-Solo/godot-mcp) | an early Godot MCP server that others built on |
| [godot-mcp (tugcantopaloglu)](https://github.com/tugcantopaloglu/godot-mcp) | batched edits, two-tool compact mode |
| [Godot MCP Pro](https://github.com/youichi-uda/godot-mcp-pro) | replaying a bug after the fix |
| [Godot MCP Native](https://github.com/yurineko73/Godot-MCP-Native) | server inside the engine |
| [Godot-MCP (IvanMurzak)](https://github.com/IvanMurzak/Godot-MCP) | one query language in place of many tools |
| [gda](https://github.com/aigengame/godot-agent) | one schema for command line and MCP |
| [Godogen](https://github.com/htdt/godogen) | asset making with a spending limit |
| [ali-engine](https://github.com/macbyclp/ali-engine) | scene facts and which object is at each pixel |

Code we reuse keeps its own copyright and licence, listed in [COPYRIGHT.txt](COPYRIGHT.txt). Our licence is Godot's: [MIT](LICENSE.txt).
