#!/usr/bin/env python3
"""Tests the agentic module against a small game with planted mistakes.

    GODOT=path/to/godot python3 test_agent.py [--pictures]
"""
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import agent  # noqa: E402

FILES = {
    "project.godot": """config_version=5
[application]
config/name="Agent Test"
run/main_scene="res://good.tscn"
[display]
window/size/viewport_width=800
window/size/viewport_height=400
[input]
hop={"deadzone": 0.5, "events": []}
""",
    "good.gd": """extends Control
var taps := 0
var hops := 0
var keys := ""
var numbers := {"a": Vector2(1, 2), "list": [1, 2.5, "x"]}
func _ready() -> void:
	$Box/Rows/Play.pressed.connect(func(): taps += 1)
func _input(event: InputEvent) -> void:
	if event.is_action_pressed("hop"): hops += 1
	if event is InputEventKey and event.pressed: keys += event.as_text_keycode() if event.unicode == 0 else char(event.unicode)
func add(a: int, b: int) -> int: return a + b
func slow() -> String:
	await get_tree().create_timer(0.3).timeout
	return "done"
func version() -> int: return 1
func complain() -> void: push_error("planted error")
""",
    "good.tscn": """[gd_scene load_steps=2 format=3]
[ext_resource type="Script" path="res://good.gd" id="1"]
[node name="Good" type="Control"]
layout_mode = 3
anchors_preset = 15
anchor_right = 1.0
anchor_bottom = 1.0
script = ExtResource("1")
[node name="Box" type="PanelContainer" parent="."]
offset_left = 100.0
offset_top = 100.0
offset_right = 400.0
offset_bottom = 300.0
[node name="Rows" type="VBoxContainer" parent="Box"]
[node name="Title" type="Label" parent="Box/Rows"]
text = "Hello there"
[node name="Play" type="Button" parent="Box/Rows"]
text = "Play"
[node name="Scroll" type="ScrollContainer" parent="."]
offset_left = 500.0
offset_right = 600.0
offset_bottom = 50.0
[node name="Long" type="Label" parent="Scroll"]
custom_minimum_size = Vector2(900, 20)
text = "May run out of its scroll box"
""",
    "bad.tscn": """[gd_scene format=3]
[node name="Bad" type="Control"]
[node name="Lost" type="Label" parent="."]
offset_left = 780.0
offset_right = 900.0
offset_bottom = 30.0
text = "Lost"
[node name="Tall" type="Label" parent="."]
offset_top = 200.0
offset_right = 100.0
offset_bottom = 220.0
text = "Fits"
[node name="Box" type="PanelContainer" parent="."]
offset_left = 200.0
offset_top = 100.0
offset_right = 300.0
offset_bottom = 150.0
[node name="Inner" type="Control" parent="Box"]
[node name="Name" type="Label" parent="Box/Inner"]
offset_top = -20.0
offset_right = 50.0
offset_bottom = 5.0
text = "Name"
[node name="Blank" type="TextureRect" parent="."]
[node name="One" type="Button" parent="."]
offset_left = 400.0
offset_right = 500.0
offset_bottom = 60.0
text = "One"
[node name="Two" type="Button" parent="."]
offset_left = 450.0
offset_right = 550.0
offset_bottom = 60.0
text = "Two"
[node name="World" type="Node3D" parent="."]
[node name="Model" type="MeshInstance3D" parent="World"]
[node name="Secret" type="Control" parent="."]
visible = false
[node name="Deep" type="Label" parent="Secret"]
text = "Deep"
""",
}
failed = 0


def check(good, what):
    global failed
    print("ok   " if good else "FAIL ", what)
    failed += not good


def main():
    pictures = "--pictures" in sys.argv
    folder = tempfile.mkdtemp(prefix="agent-test-")
    for name, text in FILES.items():
        with open(os.path.join(folder, name), "w") as f:
            f.write(text)
    began = agent.start(folder, size="800x400", headless=not pictures)
    check(began["errors"] == [], "the game starts without errors in %s s" % began["seconds"])
    game = agent.Game(folder)

    def ask(command, **args):
        return agent.send(game, command, args)

    def result(command, **args):
        reply = ask(command, **args)
        if not reply["ok"]:
            check(False, "%s %s: %s" % (command, args, reply))
        return reply.get("result")

    try:
        commands = result("help")
        listed = agent.json.load(open(os.path.join(os.path.dirname(os.path.abspath(agent.__file__)), "commands.json")))
        check(commands == listed, "commands.json matches the engine")

        found = result("find", **{"class": "Button"})
        check(found["total"] == 1 and found["nodes"][0]["text"] == "Play" and found["nodes"][0]["visible"], "find by class")
        check(result("find", text="hello*")["nodes"][0]["path"] == "/root/Good/Box/Rows/Title", "find by text")
        check(result("tree", depth=1)["name"] == "Good", "tree")
        check(result("get", node="Good", props=["numbers", "size:x"]) == {"numbers": {"a": "Vector2(1, 2)", "list": [1, 2.5, "x"]}, "size:x": 800}, "get reads values")
        check(result("get", node="Title")["text"] == "Hello there", "get shows what is not default")
        check("text: String" in str(result("api", **{"class": "Label", "match": "set_text"})["methods"]), "api")
        check("Did you mean /root/Good/Box/Rows/Title" in ask("get", node="Titel")["error"], "a misspelled node gets a suggestion")
        check("has no parameter" in ask("find", clas="Label")["error"], "a wrong parameter is refused")

        check(result("set", node="Title", props={"text": "Changed", "modulate": "#ff0000", "custom_minimum_size": [10, 40]})["custom_minimum_size"] == "Vector2(10, 40)", "set changes values")
        check("no property" in ask("set", node="Title", props={"txt": "x"})["error"], "set refuses a wrong name")
        result("undo")
        check(result("get", node="Title", props=["text"])["text"] == "Hello there", "undo")
        result("redo")
        check(result("get", node="Title", props=["text"])["text"] == "Changed", "redo")
        result("add", parent="Rows", **{"class": "Label"}, name="New", props={"text": "New one"})
        check(result("find", name="New")["total"] == 1, "add")
        saved = result("save", path="res://saved.tscn")
        check(saved["nodes"] == 8 and os.path.exists(os.path.join(folder, "saved.tscn")), "save keeps the new node (%s)" % saved)
        result("remove", node="Box")
        check(result("find", name="Rows")["total"] == 0, "remove")
        result("undo")
        check(result("save", path="res://saved.tscn")["nodes"] == 8, "undo of remove brings everything back")

        check(result("call", node="Good", method="add", args=[2, 3]) == 5, "call")
        check(result("eval", code="scene.add(4, 5) * 2") == 18, "eval")
        check(result("eval", code="await scene.slow()") == "done", "eval waits for await")
        check(result("run", code="await tree.process_frame\nawait tree.process_frame\nreturn 7") == 7, "run waits more than once")
        check(result("run", code="var n := 0\nfor i in 4:\n    n += i\nreturn n") == 6, "run with spaces for indents")
        check("has errors" in ask("eval", code="nope(")["error"], "broken code is reported")
        reply = ask("call", node="Good", method="complain")
        check("planted error" in str(reply.get("errors")), "errors of the game come with the reply")
        check("planted error" in str(result("log")), "log")

        result("input", tap="Play")
        rect = result("find", name="Play")["nodes"][0]["screen"]
        result("input", tap=[rect[0] + 5, rect[1] + 5])
        check(result("eval", code="scene.taps") == 2, "taps press a button, by node and by place")
        result("input", action="hop")
        check(result("eval", code="scene.hops") == 1, "an action")
        result("input", text="hi")
        check(result("eval", code="scene.keys") == "hi", "typed text")
        begin = time.time()
        result("wait", seconds=0.5)
        check(0.4 < time.time() - begin < 2, "wait for a time")
        result("run", code="tree.create_timer(0.2).timeout.connect(func(): scene.hops = 9)")
        check(result("wait", until="scene.hops == 9") is True, "wait until something is true")
        check("in time" in ask("wait", until="false", timeout=0.2)["error"], "waiting gives up")

        path = os.path.join(folder, "good.gd")
        source = open(path).read()
        open(path, "w").write(source.replace("return 1", "return 2"))
        result("reload", path="res://good.gd")
        check(result("eval", code="[scene.version(), scene.hops]") == [2, 9], "reload swaps the code and keeps the state")
        open(path, "w").write(source + "\nfunc broken(:\n")
        check("old one stays" in ask("reload", path="res://good.gd")["error"] and result("eval", code="scene.version()") == 2, "a broken script does not replace a good one")
        check([p["file"] for p in result("check", scripts=True)["problems"]] == ["res://good.gd"], "check finds the broken script")
        open(path, "w").write(source)
        check(result("check", scripts=True)["problems"] == [], "no false alarm on good scripts")

        result("open", path="res://good.tscn")
        problems = result("check")["problems"]
        check(problems == [], "no false alarm on the clean scene %s" % problems)
        result("open", path="res://bad.tscn")
        problems = {(p["problem"], p["node"].split("/")[-1]) for p in result("check")["problems"]}
        expected = {("off screen", "Lost"), ("outside its box", "Name"), ("no picture", "Blank"), ("buttons overlap", "One"), ("no model", "Model"), ("no 3D camera is in use", "root")}
        check(problems == expected, "check finds the planted mistakes: missed %s, extra %s" % (expected - problems, problems - expected))
        check("Secret above it is hidden" in str(result("check", node="Deep")["unseen_because"]), "check tells why a node cannot be seen")
        check(result("perf")["renderer"] != "", "perf")

        if pictures:
            shot = result("look")
            check(shot["size"] == [800, 400] and os.path.getsize(shot["path"]) > 1000, "look saves a picture")
            check(result("look", node="One")["size"] == [108, 68], "look at one node")
        else:
            check("without pictures" in ask("look")["error"], "look explains that there is no screen")

        other = agent.Game(folder)
        other.connect()
        other.socket.close()
        session = agent.json.load(open(agent.session_file(folder)))
        raw = agent.socket.create_connection(("127.0.0.1", session["port"]))
        raw.sendall(b'{"id": 1, "cmd": "help"}\n')
        check("Wrong token" in raw.makefile().readline(), "nobody gets in without the token")
    finally:
        print(agent.stop(folder))
    print("all good" if not failed else "%d failed" % failed)
    return failed


if __name__ == "__main__":
    sys.exit(main())
