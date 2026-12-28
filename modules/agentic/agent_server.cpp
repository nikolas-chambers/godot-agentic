/**************************************************************************/
/*  agent_server.cpp                                                      */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "agent_server.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/input/input.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "core/variant/variant_parser.h"
#include "main/performance.h"
#include "scene/gui/base_button.h"
#include "scene/gui/control.h"
#include "scene/gui/label.h"
#include "scene/gui/panel_container.h"
#include "scene/gui/scroll_container.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/style_box.h"
#include "scene/resources/texture.h"
#include "servers/display/display_server.h"

AgentServer *AgentServer::singleton = nullptr;

// One list for everything: "help" sends it, and the command line and MCP are made from it.
// Parameters: name:type, with ? for optional ones.
const AgentServer::Command AgentServer::COMMANDS[] = {
	{ "help", "", "List all commands.", &AgentServer::_cmd_help },
	{ "find", "class:string? name:string? text:string? group:string? script:string? visible:bool? in:string? props:array? limit:int?", "Find nodes. name and text may use * wildcards. Gives path, class, text, place, and whether each is visible.", &AgentServer::_cmd_find },
	{ "tree", "node:string? depth:int?", "Show the nodes below a node (default: the current scene, 3 levels).", &AgentServer::_cmd_tree },
	{ "get", "node:string props:array?", "Read properties of a node or resource. Without props: everything that differs from the default.", &AgentServer::_cmd_get },
	{ "api", "class:string match:string? all:bool?", "Show the properties, methods and signals of a class, own ones only unless all is true.", &AgentServer::_cmd_api },
	{ "set", "node:string props:object", "Change properties. Values are JSON or Godot text such as \"Vector3(1, 2, 3)\" or \"res://a.png\". Can be undone.", &AgentServer::_cmd_set },
	{ "call", "node:string method:string args:array?", "Call a method and get what it returns.", &AgentServer::_cmd_call },
	{ "eval", "code:string timeout:float?", "Work out one GDScript expression. tree, root and scene are ready to use; await works.", &AgentServer::_cmd_eval },
	{ "run", "code:string timeout:float?", "Run GDScript lines. tree, root and scene are ready to use; await works; use return to answer.", &AgentServer::_cmd_run },
	{ "add", "parent:string? class:string? scene:string? name:string? props:object?", "Add a node of a class, or an instance of a scene file. Can be undone.", &AgentServer::_cmd_add },
	{ "remove", "node:string", "Take a node out. Can be undone.", &AgentServer::_cmd_remove },
	{ "undo", "", "Undo the last set, add or remove.", &AgentServer::_cmd_undo },
	{ "redo", "", "Redo what was undone.", &AgentServer::_cmd_redo },
	{ "save", "path:string node:string?", "Save a node and all below it as a scene file.", &AgentServer::_cmd_save },
	{ "open", "path:string", "Change to another scene file. Undo history starts over.", &AgentServer::_cmd_open },
	{ "reload", "path:string", "Load a changed script file into the running game, keeping its state.", &AgentServer::_cmd_reload },
	{ "input", "tap:any? drag:array? key:string? action:string? text:string? hold:float? touch:bool?", "Play the game. tap: [x, y] or a node. drag: [[x, y], [x, y]]. key: \"Enter\" or \"Ctrl+S\". action: an input map name. Answers when it is let go.", &AgentServer::_cmd_input },
	{ "wait", "frames:int? seconds:float? until:string? timeout:float?", "Let the game run for a while, or until a GDScript expression is true.", &AgentServer::_cmd_wait },
	{ "look", "path:string node:string? rect:array? width:int?", "Save a picture of the game, or only of one node or [x, y, w, h], as a PNG file.", &AgentServer::_cmd_look },
	{ "check", "node:string? scripts:bool?", "Find problems: text outside its box, things off screen, missing pictures and models, overlapping buttons. With node: why it cannot be seen. With scripts: errors in all script files.", &AgentServer::_cmd_check },
	{ "log", "since:int? limit:int?", "Show errors and warnings of the game. Replies to other commands also carry new ones.", &AgentServer::_cmd_log },
	{ "perf", "", "Show speed, memory and drawing numbers.", &AgentServer::_cmd_perf },
	{ "quit", "", "End the game.", &AgentServer::_cmd_quit },
};

void AgentServer::start_if_asked() {
#ifdef DEBUG_ENABLED
	const String port = OS::get_singleton()->get_environment("GODOT_AGENT_PORT");
	const String secret = OS::get_singleton()->get_environment("GODOT_AGENT_TOKEN");
	if (port.is_empty() || singleton != nullptr) {
		return;
	}
	ERR_FAIL_COND_MSG(secret.length() < 16, "Agent: GODOT_AGENT_TOKEN must have at least 16 characters.");
	Ref<TCPServer> listener;
	listener.instantiate();
	ERR_FAIL_COND_MSG(listener->listen(port.to_int(), IPAddress("127.0.0.1")) != OK, "Agent: cannot listen on port " + port + ".");

	singleton = memnew(AgentServer);
	singleton->server = listener;
	singleton->token = secret;
	singleton->history = memnew(UndoRedo);
	singleton->error_handler.errfunc = _on_error;
	singleton->error_handler.userdata = singleton;
	add_error_handler(&singleton->error_handler);
	SceneTree::add_idle_callback(_poll_static);
#endif
}

void AgentServer::stop() {
	if (singleton != nullptr) {
		remove_error_handler(&singleton->error_handler);
		memdelete(singleton);
		singleton = nullptr;
	}
}

AgentServer::~AgentServer() {
	if (history != nullptr) {
		memdelete(history);
	}
}

void AgentServer::_poll_static() {
	if (singleton != nullptr) {
		singleton->_poll();
	}
}

void AgentServer::_on_error(void *p_self, const char *p_func, const char *p_file, int p_line, const char *p_error, const char *p_message, bool p_editor_notify, ErrorHandlerType p_type) {
	AgentServer *self = static_cast<AgentServer *>(p_self);
	static const char *kinds[] = { "error", "warning", "script error", "shader error" };
	const String error = String::utf8(p_error);
	const String message = String::utf8(p_message);
	const String text = message.is_empty() ? error : message;
	const String where = String::utf8(p_file) + ":" + itos(p_line);

	MutexLock lock(self->notes_mutex);
	self->last_note++;
	for (Note &note : self->notes) {
		if (note.text == text && note.where == where) {
			note.count++;
			note.id = self->last_note;
			return;
		}
	}
	if (self->notes.size() >= 500) {
		self->notes.remove_at(0);
	}
	Note note;
	note.id = self->last_note;
	note.kind = kinds[p_type];
	note.text = text;
	note.where = where;
	self->notes.push_back(note);
}

Array AgentServer::_notes_since(int64_t p_id, int p_limit) {
	Array out;
	MutexLock lock(notes_mutex);
	for (const Note &note : notes) {
		if (note.id > p_id) {
			Dictionary d;
			d["id"] = note.id;
			d["kind"] = note.kind;
			d["text"] = note.text;
			d["where"] = note.where;
			if (note.count > 1) {
				d["times"] = note.count;
			}
			out.push_back(d);
		}
	}
	return out.size() > p_limit ? out.slice(out.size() - p_limit) : out;
}

//// Talking ////

void AgentServer::_poll() {
	if (!sized) {
		// Without a display the screen is tiny. Use the size that the game is made for.
		sized = true;
		if (DisplayServer::get_singleton()->get_name() == "headless") {
			Size2i size(GLOBAL_GET("display/window/size/viewport_width"), GLOBAL_GET("display/window/size/viewport_height"));
			const Vector<int> wanted = OS::get_singleton()->get_environment("GODOT_AGENT_SIZE").split_ints("x");
			if (wanted.size() == 2 && wanted[0] > 0 && wanted[1] > 0) {
				size = Size2i(wanted[0], wanted[1]);
			}
			_tree()->get_root()->set_size(size);
		}
	}
	if (server->is_connection_available()) {
		// A new caller takes over from an old one.
		client = server->take_connection();
		client->set_no_delay(true);
		trusted = false;
		inbox.clear();
		busy = false;
		waiting = WAIT_NOTHING;
		code.unref();
	}
	if (busy) {
		_continue();
	}
	if (client.is_valid()) {
		client->poll();
		if (client->get_status() != StreamPeerTCP::STATUS_CONNECTED) {
			client.unref();
			return;
		}
		_read();
	}
}

void AgentServer::_read() {
	const int size = client->get_available_bytes();
	if (size > 0) {
		const int at = inbox.size();
		if (at + size > 16 * 1024 * 1024) {
			client->disconnect_from_host();
			return;
		}
		inbox.resize(at + size);
		int got = 0;
		client->get_partial_data(inbox.ptrw() + at, size, got);
		inbox.resize(at + got);
	}
	while (!busy && client.is_valid()) {
		const int end = inbox.find('\n');
		if (end < 0) {
			return;
		}
		const String line = String::utf8((const char *)inbox.ptr(), end);
		inbox = inbox.slice(end + 1);
		_handle(line);
	}
}

void AgentServer::_send(const Dictionary &p_reply) {
	if (client.is_valid()) {
		const CharString text = (JSON::stringify(p_reply, "", false) + "\n").utf8();
		client->put_data((const uint8_t *)text.get_data(), text.length());
	}
}

void AgentServer::_reply(const Variant &p_result) {
	if (!busy) {
		return;
	}
	Dictionary reply;
	reply["id"] = request_id;
	reply["ok"] = true;
	reply["result"] = p_result;
	const Array errors = _notes_since(notes_at_start, 20);
	if (!errors.is_empty()) {
		reply["errors"] = errors;
	}
	busy = false;
	waiting = WAIT_NOTHING;
	code.unref();
	code_state.unref();
	_send(reply);
}

void AgentServer::_fail(const String &p_why) {
	if (!busy) {
		return;
	}
	Dictionary reply;
	reply["id"] = request_id;
	reply["ok"] = false;
	reply["error"] = p_why;
	const Array errors = _notes_since(notes_at_start, 20);
	if (!errors.is_empty()) {
		reply["errors"] = errors;
	}
	busy = false;
	waiting = WAIT_NOTHING;
	code.unref();
	code_state.unref();
	_send(reply);
}

void AgentServer::_handle(const String &p_line) {
	Ref<JSON> json;
	json.instantiate();
	const bool valid = json->parse(p_line) == OK && json->get_data().get_type() == Variant::DICTIONARY;
	const Dictionary request = valid ? Dictionary(json->get_data()) : Dictionary();
	busy = true;
	request_id = request.get("id", Variant());
	{
		MutexLock lock(notes_mutex);
		notes_at_start = last_note;
	}
	if (!trusted) {
		// The first line must hold the token.
		if (String(request.get("token", "")) != token) {
			_fail("Wrong token.");
			client->disconnect_from_host();
			return;
		}
		trusted = true;
		_reply("hello");
		return;
	}
	if (!valid) {
		_fail("Not a JSON object: " + json->get_error_message());
		return;
	}
	const String name = request.get("cmd", "");
	const Variant args = request.get("args", Dictionary());
	if (args.get_type() != Variant::DICTIONARY) {
		_fail("args must be an object.");
		return;
	}
	for (const Command &command : COMMANDS) {
		if (name == command.name) {
			// A wrong parameter name should not pass unseen.
			const Vector<String> params = String(command.params).split(" ", false);
			const Dictionary given = args;
			for (const Variant &key : given.keys()) {
				bool known = false;
				for (const String &param : params) {
					known = known || param.get_slicec(':', 0) == String(key);
				}
				if (!known) {
					_fail(vformat("%s has no parameter \"%s\". It takes: %s", name, key, command.params));
					return;
				}
			}
			for (const String &param : params) {
				if (!param.ends_with("?") && !given.has(param.get_slicec(':', 0))) {
					_fail(vformat("%s needs the parameter \"%s\". It takes: %s", name, param.get_slicec(':', 0), command.params));
					return;
				}
			}
			(this->*command.handler)(given);
			return;
		}
	}
	_fail("No command \"" + name + "\". See help.");
}

void AgentServer::_continue() {
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	switch (waiting) {
		case WAIT_NOTHING: {
		} break;
		case WAIT_FRAMES: {
			for (const Press &press : presses) {
				if (press.frame == press_frame) {
					Input::get_singleton()->parse_input_event(press.event);
				}
			}
			press_frame++;
			if (--frames_left <= 0) {
				presses.clear();
				_reply(true);
			}
		} break;
		case WAIT_TIME: {
			if (now >= finish_at) {
				_reply(true);
			}
		} break;
		case WAIT_UNTIL: {
			Callable::CallError error;
			const Variant result = code->callp(SNAME("run"), nullptr, 0, error);
			if (result.booleanize()) {
				_reply(true);
			} else if (now >= give_up_at) {
				_fail("It did not become true in time.");
			}
		} break;
		case WAIT_CODE: {
			if (now >= give_up_at) {
				_fail("The code did not finish in time.");
			}
		} break;
		case WAIT_LOOK: {
			if (--frames_left <= 0) {
				_take_picture();
			}
		} break;
	}
}

//// Values ////

SceneTree *AgentServer::_tree() const {
	return SceneTree::get_singleton();
}

Node *AgentServer::_scene() const {
	Node *scene = nullptr;
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		scene = _tree()->get_edited_scene_root();
	}
#endif
	if (scene == nullptr) {
		scene = _tree()->get_current_scene();
	}
	return scene != nullptr ? scene : _tree()->get_root();
}

// Turns a value into something JSON can hold, short enough to read.
Variant AgentServer::_describe(const Variant &p_value, int p_depth) {
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::STRING:
			return p_value;
		case Variant::FLOAT: {
			const double number = p_value;
			return Math::is_finite(number) ? p_value : Variant(String::num(number));
		}
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::OBJECT: {
			Object *object = p_value.get_validated_object();
			if (object == nullptr) {
				return Variant();
			}
			const Node *node = Object::cast_to<Node>(object);
			if (node != nullptr && node->is_inside_tree()) {
				return String(node->get_path());
			}
			const Resource *resource = Object::cast_to<Resource>(object);
			if (resource != nullptr && !resource->get_path().is_empty()) {
				return resource->get_path();
			}
			return vformat("<%s #%d>", object->get_class(), (int64_t)object->get_instance_id());
		}
		case Variant::DICTIONARY: {
			const Dictionary from = p_value;
			if (p_depth > 6) {
				return vformat("<dictionary of %d>", from.size());
			}
			Dictionary out;
			for (const Variant &key : from.keys()) {
				if (out.size() >= 200) {
					out["..."] = vformat("%d more", from.size() - 200);
					break;
				}
				const Variant name = _describe(key, p_depth + 1);
				out[name.get_type() == Variant::STRING ? name : Variant(key.get_construct_string())] = _describe(from[key], p_depth + 1);
			}
			return out;
		}
		default: {
			if (p_value.is_array()) {
				const Array from = p_value;
				if (p_depth > 6) {
					return vformat("<array of %d>", from.size());
				}
				Array out;
				for (int i = 0; i < from.size(); i++) {
					if (i >= 200) {
						out.push_back(vformat("... %d more", from.size() - 200));
						break;
					}
					out.push_back(_describe(from[i], p_depth + 1));
				}
				return out;
			}
			return p_value.get_construct_string();
		}
	}
}

// Turns JSON into a value of the wanted type.
Variant AgentServer::_understand(const Variant &p_value, Variant::Type p_type, String &r_error) {
	if (p_value.is_array() && (p_type == Variant::VECTOR2 || p_type == Variant::VECTOR2I || p_type == Variant::VECTOR3 || p_type == Variant::VECTOR3I || p_type == Variant::COLOR || p_type == Variant::RECT2 || p_type == Variant::VECTOR4)) {
		const Array list = p_value;
		LocalVector<const Variant *> parts;
		for (int i = 0; i < list.size(); i++) {
			parts.push_back(&list[i]);
		}
		Variant out;
		Callable::CallError error;
		Variant::construct(p_type, out, parts.ptr(), parts.size(), error);
		if (error.error != Callable::CallError::CALL_OK) {
			r_error = "Wrong number of values for " + Variant::get_type_name(p_type) + ".";
		}
		return out;
	}
	if (p_value.get_type() != Variant::STRING || p_type == Variant::STRING || p_type == Variant::STRING_NAME || p_type == Variant::NODE_PATH) {
		return p_value;
	}
	const String text = p_value;
	if (text.begins_with("res://") || text.begins_with("user://") || text.begins_with("uid://")) {
		if (p_type == Variant::OBJECT || p_type == Variant::NIL) {
			const Ref<Resource> resource = ResourceLoader::load(text);
			if (resource.is_null()) {
				r_error = "Cannot load " + text + ".";
			}
			return resource;
		}
	}
	if (p_type == Variant::NIL) {
		return p_value;
	}
	if (p_type == Variant::COLOR && !text.contains_char('(')) {
		if (!Color::html_is_valid(text) && Color::find_named_color(text) < 0) {
			r_error = "\"" + text + "\" is not a color.";
		}
		return Color::from_string(text, Color());
	}
	VariantParser::StreamString stream;
	stream.s = text;
	Variant out;
	int line = 0;
	String why;
	if (VariantParser::parse(&stream, out, why, line) != OK) {
		r_error = "Cannot read \"" + text + "\" as " + Variant::get_type_name(p_type) + ": " + why;
	}
	return out;
}

Object *AgentServer::_target(const Dictionary &p_args, const String &p_key) {
	const String name = p_args.get(p_key, "");
	Node *root = _tree()->get_root();
	Node *scene = _scene();
	if (name.is_empty() || name == ".") {
		return scene;
	}
	if (name.begins_with("#")) {
		Object *object = ObjectDB::get_instance(ObjectID((uint64_t)name.substr(1).to_int()));
		if (object == nullptr) {
			_fail("Nothing has the number " + name + ".");
		}
		return object;
	}
	if (name.begins_with("res://")) {
		// Kept by the loader's cache only while the game uses it, so hold on to it for this request.
		static Ref<Resource> held;
		held = ResourceLoader::load(name);
		if (held.is_null()) {
			_fail("Cannot load " + name + ".");
		}
		return held.ptr();
	}
	Node *node = name.begins_with("/") ? root->get_node_or_null(name) : scene->get_node_or_null(name);
	if (node == nullptr && !name.contains_char('/')) {
		node = scene->find_child(name, true, false);
		if (node == nullptr) {
			node = root->find_child(name, true, false);
		}
	}
	if (node == nullptr && Engine::get_singleton()->has_singleton(name)) {
		return Engine::get_singleton()->get_singleton_object(name);
	}
	if (node == nullptr) {
		// Suggest what was probably meant.
		const String wanted = name.get_file();
		String best;
		float best_score = 0.45;
		LocalVector<Node *> todo;
		todo.push_back(root);
		for (uint32_t i = 0; i < todo.size() && i < 20000; i++) {
			const float score = String(todo[i]->get_name()).to_lower().similarity(wanted.to_lower());
			if (score > best_score) {
				best_score = score;
				best = String(todo[i]->get_path());
			}
			for (int c = 0; c < todo[i]->get_child_count(false); c++) {
				todo.push_back(todo[i]->get_child(c, false));
			}
		}
		_fail("No node \"" + name + "\"." + (best.is_empty() ? String(" Use find.") : " Did you mean " + best + "?"));
	}
	return node;
}

Node *AgentServer::_node(const Dictionary &p_args, const String &p_key) {
	Object *object = _target(p_args, p_key);
	Node *node = Object::cast_to<Node>(object);
	if (object != nullptr && node == nullptr) {
		_fail(String(p_args[p_key]) + " is not a node.");
	}
	return node;
}

// Where a node is drawn, in game screen coordinates.
bool AgentServer::_place_on_screen(Node *p_node, Rect2 &r_rect) const {
	const Control *control = Object::cast_to<Control>(p_node);
	if (control != nullptr) {
		r_rect = control->get_global_transform_with_canvas().xform(Rect2(Point2(), control->get_size()));
		return true;
	}
	const CanvasItem *item = Object::cast_to<CanvasItem>(p_node);
	if (item != nullptr) {
		r_rect = Rect2(item->get_global_transform_with_canvas().get_origin(), Size2());
		return true;
	}
	if (p_node->is_class("Node3D")) {
		Object *camera = p_node->get_viewport()->call("get_camera_3d");
		if (camera == nullptr) {
			return false;
		}
		const Transform3D at = p_node->get("global_transform");
		if (camera->call("is_position_behind", at.origin)) {
			return false;
		}
		if (p_node->is_class("VisualInstance3D")) {
			const AABB box = at.xform(AABB(p_node->call("get_aabb")));
			for (int i = 0; i < 8; i++) {
				const Vector3 corner = box.get_endpoint(i);
				if (camera->call("is_position_behind", corner)) {
					return false;
				}
				const Point2 point = camera->call("unproject_position", corner);
				if (i == 0) {
					r_rect = Rect2(point, Size2());
				} else {
					r_rect.expand_to(point);
				}
			}
		} else {
			r_rect = Rect2(camera->call("unproject_position", at.origin), Size2());
		}
		return true;
	}
	return false;
}

Dictionary AgentServer::_summary(Node *p_node) const {
	Dictionary out;
	out["path"] = String(p_node->get_path());
	out["class"] = p_node->get_class();
	const Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		out["script"] = script->get_path();
	}
	bool valid = false;
	const Variant text = p_node->get("text", &valid);
	if (valid && text.get_type() == Variant::STRING && !String(text).is_empty()) {
		out["text"] = String(text).left(200);
	}
	if (p_node->has_method("is_visible_in_tree")) {
		out["visible"] = p_node->call("is_visible_in_tree");
	}
	if (p_node->is_class("Node3D")) {
		out["position"] = p_node->get("global_position").get_construct_string();
	}
	Rect2 rect;
	if (_place_on_screen(p_node, rect)) {
		Array screen;
		screen.push_back(Math::round(rect.position.x));
		screen.push_back(Math::round(rect.position.y));
		if (rect.has_area()) {
			screen.push_back(Math::round(rect.size.x));
			screen.push_back(Math::round(rect.size.y));
		}
		out["screen"] = screen;
	}
	return out;
}

Dictionary AgentServer::_branch(Node *p_node, int p_depth) const {
	Dictionary out;
	out["name"] = String(p_node->get_name());
	out["class"] = p_node->get_class();
	const Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		out["script"] = script->get_path();
	}
	const int count = p_node->get_child_count(false);
	if (count > 0 && p_depth <= 0) {
		out["children"] = count;
	} else if (count > 0) {
		Array children;
		for (int i = 0; i < count; i++) {
			if (i >= 100) {
				children.push_back(vformat("... %d more", count - 100));
				break;
			}
			children.push_back(_branch(p_node->get_child(i, false), p_depth - 1));
		}
		out["children"] = children;
	}
	return out;
}

//// Finding and reading ////

void AgentServer::_cmd_help(const Dictionary &p_args) {
	Array out;
	for (const Command &command : COMMANDS) {
		Dictionary d;
		d["name"] = command.name;
		d["params"] = command.params;
		d["help"] = command.help;
		out.push_back(d);
	}
	_reply(out);
}

void AgentServer::_cmd_find(const Dictionary &p_args) {
	Node *top = p_args.has("in") ? _node(p_args, "in") : _tree()->get_root();
	if (top == nullptr) {
		return;
	}
	const String type = p_args.get("class", "");
	const String name = p_args.get("name", "");
	const String text = p_args.get("text", "");
	const String group = p_args.get("group", "");
	const String script_name = p_args.get("script", "");
	const Array props = p_args.get("props", Array());
	const int limit = p_args.get("limit", 50);

	Array found;
	int total = 0;
	LocalVector<Node *> todo;
	todo.push_back(top);
	for (uint32_t i = 0; i < todo.size(); i++) {
		Node *node = todo[i];
		for (int c = 0; c < node->get_child_count(false); c++) {
			todo.push_back(node->get_child(c, false));
		}
		const Ref<Script> script = node->get_script();
		if (!type.is_empty() && !node->is_class(type)) {
			// It may be the class_name of a script.
			bool same = false;
			for (Ref<Script> s = script; s.is_valid() && !same; s = s->get_base_script()) {
				same = String(s->get_global_name()) == type;
			}
			if (!same) {
				continue;
			}
		}
		if (!name.is_empty() && !String(node->get_name()).matchn(name)) {
			continue;
		}
		if (!text.is_empty()) {
			const Variant has = node->get("text");
			if (has.get_type() != Variant::STRING || !String(has).matchn(text)) {
				continue;
			}
		}
		if (!group.is_empty() && !node->is_in_group(group)) {
			continue;
		}
		if (!script_name.is_empty() && (script.is_null() || !script->get_path().contains(script_name))) {
			continue;
		}
		if (p_args.has("visible")) {
			const bool visible = node->has_method("is_visible_in_tree") && bool(node->call("is_visible_in_tree"));
			if (visible != bool(p_args["visible"])) {
				continue;
			}
		}
		total++;
		if (found.size() < limit) {
			Dictionary d = _summary(node);
			for (const Variant &prop : props) {
				d[prop] = _describe(node->get(prop));
			}
			found.push_back(d);
		}
	}
	Dictionary out;
	out["total"] = total;
	out["nodes"] = found;
	_reply(out);
}

void AgentServer::_cmd_tree(const Dictionary &p_args) {
	Node *node = _node(p_args);
	if (node != nullptr) {
		_reply(_branch(node, p_args.get("depth", 3)));
	}
}

void AgentServer::_cmd_get(const Dictionary &p_args) {
	Object *object = _target(p_args);
	if (object == nullptr) {
		return;
	}
	Dictionary out;
	if (p_args.has("props")) {
		const Array props = p_args["props"];
		for (const Variant &prop : props) {
			bool valid = false;
			const Variant value = object->get_indexed(NodePath(String(prop)).get_as_property_path().get_subnames(), &valid);
			if (!valid) {
				_fail(vformat("%s has no property \"%s\". See api.", object->get_class(), prop));
				return;
			}
			out[prop] = _describe(value);
		}
		_reply(out);
		return;
	}
	List<PropertyInfo> list;
	object->get_property_list(&list);
	out["class"] = object->get_class();
	for (const PropertyInfo &info : list) {
		if (!(info.usage & (PROPERTY_USAGE_STORAGE | PROPERTY_USAGE_SCRIPT_VARIABLE))) {
			continue;
		}
		const Variant value = object->get(info.name);
		bool valid = false;
		const Variant normal = ClassDB::class_get_default_property_value(object->get_class_name(), info.name, &valid);
		if (!valid || value != normal) {
			out[info.name] = _describe(value, 3);
		}
	}
	_reply(out);
}

static String _type_name(const PropertyInfo &p_info) {
	if (p_info.class_name != StringName()) {
		return p_info.class_name;
	}
	if (p_info.type == Variant::NIL) {
		return (p_info.usage & PROPERTY_USAGE_NIL_IS_VARIANT) ? "Variant" : "void";
	}
	return Variant::get_type_name(p_info.type);
}

static String _signature(const MethodInfo &p_info) {
	String out = p_info.name + "(";
	const int first_default = p_info.arguments.size() - p_info.default_arguments.size();
	for (int i = 0; i < p_info.arguments.size(); i++) {
		out += (i > 0 ? ", " : "") + p_info.arguments[i].name + ": " + _type_name(p_info.arguments[i]);
		if (i >= first_default) {
			out += " = " + p_info.default_arguments[i - first_default].get_construct_string();
		}
	}
	return out + ")";
}

void AgentServer::_cmd_api(const Dictionary &p_args) {
	const String name = p_args["class"];
	const String match = "*" + String(p_args.get("match", "")) + "*";
	const bool own = !bool(p_args.get("all", false));
	List<PropertyInfo> properties;
	List<MethodInfo> methods;
	List<MethodInfo> signals;
	Dictionary out;
	if (ClassDB::class_exists(name)) {
		ClassDB::get_property_list(name, &properties, own);
		ClassDB::get_method_list(name, &methods, own);
		ClassDB::get_signal_list(name, &signals, own);
		out["inherits"] = String(ClassDB::get_parent_class(name));
	} else if (ScriptServer::is_global_class(name)) {
		const Ref<Script> script = ResourceLoader::load(ScriptServer::get_global_class_path(name));
		if (script.is_null()) {
			_fail("Cannot load the script of " + name + ".");
			return;
		}
		script->get_script_property_list(&properties);
		script->get_script_method_list(&methods);
		script->get_script_signal_list(&signals);
		out["inherits"] = String(ScriptServer::get_global_class_base(name));
		out["script"] = script->get_path();
	} else {
		_fail("No class \"" + name + "\".");
		return;
	}
	Dictionary property_list;
	for (const PropertyInfo &info : properties) {
		if ((info.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP | PROPERTY_USAGE_INTERNAL)) || !info.name.matchn(match)) {
			continue;
		}
		property_list[info.name] = _type_name(info) + (info.hint == PROPERTY_HINT_ENUM ? " {" + info.hint_string + "}" : String());
	}
	Array method_list;
	for (const MethodInfo &info : methods) {
		if (info.name.matchn(match)) {
			method_list.push_back(_signature(info) + " -> " + _type_name(info.return_val));
		}
	}
	Array signal_list;
	for (const MethodInfo &info : signals) {
		if (info.name.matchn(match)) {
			signal_list.push_back(_signature(info));
		}
	}
	out["properties"] = property_list;
	out["methods"] = method_list;
	out["signals"] = signal_list;
	_reply(out);
}

//// Changing ////

// Turns the given values into ones that fit the properties.
bool AgentServer::_read_values(Object *p_object, const Dictionary &p_values, LocalVector<Variant> &r_values) {
	for (const Variant &key : p_values.keys()) {
		bool valid = false;
		const Variant old = p_object->get(key, &valid);
		if (!valid) {
			_fail(vformat("%s has no property \"%s\". See api.", p_object->get_class(), key));
			return false;
		}
		Variant::Type type = old.get_type();
		if (type == Variant::NIL) {
			// An empty object property, or a script variable without a type.
			List<PropertyInfo> list;
			p_object->get_property_list(&list);
			for (const PropertyInfo &info : list) {
				if (info.name == String(key)) {
					type = info.type;
				}
			}
		}
		String error;
		r_values.push_back(_understand(p_values[key], type, error));
		if (!error.is_empty()) {
			_fail(String(key) + ": " + error);
			return false;
		}
	}
	return true;
}

void AgentServer::_cmd_set(const Dictionary &p_args) {
	Object *object = _target(p_args);
	if (object == nullptr) {
		return;
	}
	const Dictionary values = p_args["props"];
	LocalVector<Variant> fitting;
	if (!_read_values(object, values, fitting)) {
		return;
	}
	history->create_action("set");
	int i = 0;
	for (const Variant &key : values.keys()) {
		history->add_do_property(object, key, fitting[i++]);
		history->add_undo_property(object, key, object->get(key));
	}
	history->commit_action();
	// Tell what the values became: a setter may have changed them.
	Dictionary out;
	for (const Variant &key : values.keys()) {
		out[key] = _describe(object->get(key));
	}
	_reply(out);
}

void AgentServer::_cmd_call(const Dictionary &p_args) {
	Object *object = _target(p_args);
	if (object == nullptr) {
		return;
	}
	const StringName method = p_args["method"];
	if (!object->has_method(method)) {
		_fail(vformat("%s has no method \"%s\". See api.", object->get_class(), method));
		return;
	}
	MethodInfo info;
	List<MethodInfo> list;
	object->get_method_list(&list);
	for (const MethodInfo &m : list) {
		if (m.name == String(method)) {
			info = m;
			break;
		}
	}
	const Array given = p_args.get("args", Array());
	LocalVector<Variant> values;
	for (int i = 0; i < given.size(); i++) {
		String error;
		values.push_back(_understand(given[i], i < info.arguments.size() ? info.arguments[i].type : Variant::NIL, error));
		if (!error.is_empty()) {
			_fail(error);
			return;
		}
	}
	LocalVector<const Variant *> pointers;
	for (const Variant &value : values) {
		pointers.push_back(&value);
	}
	Callable::CallError error;
	const Variant result = object->callp(method, pointers.ptr(), pointers.size(), error);
	if (error.error != Callable::CallError::CALL_OK) {
		_fail(Variant::get_call_error_text(object, method, pointers.ptr(), pointers.size(), error));
		return;
	}
	_reply(_describe(result));
}

Ref<RefCounted> AgentServer::_compile(const String &p_body) {
	Ref<Script> script = Ref<Script>(Object::cast_to<Script>(ClassDB::instantiate("GDScript")));
	if (script.is_null()) {
		_fail("This build has no GDScript.");
		return Ref<RefCounted>();
	}
	String source = "extends RefCounted\nvar tree: SceneTree\nvar root: Window\nvar scene: Node\nfunc run():\n";
	for (const String &line : p_body.split("\n")) {
		// Scripts here are indented with tabs. Accept four spaces too.
		int spaces = 0;
		while (spaces < line.length() && line[spaces] == ' ') {
			spaces++;
		}
		source += "\t" + String("\t").repeat(spaces / 4) + line.substr(spaces - spaces % 4) + "\n";
	}
	script->set_source_code(source);
	if (script->reload() != OK) {
		_fail("The code has errors. Line numbers are 5 too high.");
		return Ref<RefCounted>();
	}
	Ref<RefCounted> holder;
	holder.instantiate();
	holder->set_script(script);
	holder->set("tree", _tree());
	holder->set("root", Variant(static_cast<Object *>(_tree()->get_root())));
	holder->set("scene", _scene());
	return holder;
}

void AgentServer::_run_code(const String &p_body, const Dictionary &p_args) {
	const Ref<RefCounted> holder = _compile(p_body);
	if (holder.is_null()) {
		return;
	}
	code = holder;
	Callable::CallError error;
	const Variant result = holder->callp(SNAME("run"), nullptr, 0, error);
	Object *object = result.get_validated_object();
	if (object != nullptr && object->get_class() == "GDScriptFunctionState") {
		// It is waiting for something. The answer comes when it is done.
		waiting = WAIT_CODE;
		// Only this object tells about the end, even after more than one await.
		code_state = result;
		give_up_at = OS::get_singleton()->get_ticks_msec() + uint64_t(double(p_args.get("timeout", 20.0)) * 1000.0);
		object->connect("completed", callable_mp(this, &AgentServer::_code_done), CONNECT_ONE_SHOT);
		return;
	}
	_reply(_describe(result));
}

void AgentServer::_code_done(const Variant &p_result) {
	if (waiting == WAIT_CODE) {
		_reply(_describe(p_result));
	}
}

void AgentServer::_cmd_eval(const Dictionary &p_args) {
	_run_code("return " + String(p_args["code"]).strip_edges(), p_args);
}

void AgentServer::_cmd_run(const Dictionary &p_args) {
	_run_code(p_args["code"], p_args);
}

void AgentServer::_cmd_add(const Dictionary &p_args) {
	Node *parent = _node(p_args, "parent");
	if (parent == nullptr) {
		return;
	}
	Node *node = nullptr;
	if (p_args.has("scene")) {
		const Ref<PackedScene> scene = ResourceLoader::load(p_args["scene"]);
		if (scene.is_null()) {
			_fail("Cannot load the scene " + String(p_args["scene"]) + ".");
			return;
		}
		node = scene->instantiate();
	} else {
		const String type = p_args.get("class", "Node");
		if (ScriptServer::is_global_class(type)) {
			const Ref<Script> script = ResourceLoader::load(ScriptServer::get_global_class_path(type));
			node = Object::cast_to<Node>(ClassDB::instantiate(ScriptServer::get_global_class_native_base(type)));
			if (node != nullptr) {
				node->set_script(script);
			}
		} else if (ClassDB::can_instantiate(type) && ClassDB::is_parent_class(type, "Node")) {
			node = Object::cast_to<Node>(ClassDB::instantiate(type));
		}
	}
	if (node == nullptr) {
		_fail("Cannot make this node.");
		return;
	}
	if (p_args.has("name")) {
		node->set_name(p_args["name"]);
	}
	const Dictionary values = p_args.get("props", Dictionary());
	LocalVector<Variant> fitting;
	if (!_read_values(node, values, fitting)) {
		memdelete(node);
		return;
	}
	int i = 0;
	for (const Variant &key : values.keys()) {
		node->set(key, fitting[i++]);
	}
	history->create_action("add");
	Node *owner = _scene();
	history->add_do_method(Callable(parent, "add_child").bind(node, true));
	if (owner != node) {
		history->add_do_property(node, "owner", owner);
	}
	history->add_do_reference(node);
	history->add_undo_method(Callable(parent, "remove_child").bind(node));
	history->commit_action();
	_reply(_summary(node));
}

void AgentServer::_cmd_remove(const Dictionary &p_args) {
	Node *node = _node(p_args);
	if (node == nullptr) {
		return;
	}
	Node *parent = node->get_parent();
	if (parent == nullptr) {
		_fail("The root cannot be removed.");
		return;
	}
	history->create_action("remove");
	history->add_do_method(Callable(parent, "remove_child").bind(node));
	history->add_undo_method(Callable(parent, "add_child").bind(node, true));
	history->add_undo_method(Callable(parent, "move_child").bind(node, node->get_index()));
	// Leaving the tree clears the owners, which saving needs.
	LocalVector<Node *> todo;
	todo.push_back(node);
	for (uint32_t i = 0; i < todo.size(); i++) {
		if (todo[i]->get_owner() != nullptr) {
			history->add_undo_property(todo[i], "owner", todo[i]->get_owner());
		}
		for (int c = 0; c < todo[i]->get_child_count(false); c++) {
			todo.push_back(todo[i]->get_child(c, false));
		}
	}
	history->add_undo_reference(node);
	history->commit_action();
	_reply(true);
}

void AgentServer::_cmd_undo(const Dictionary &p_args) {
	const String what = history->get_current_action_name();
	if (history->undo()) {
		_reply("undid " + what);
	} else {
		_fail("Nothing to undo.");
	}
}

void AgentServer::_cmd_redo(const Dictionary &p_args) {
	if (history->redo()) {
		_reply("redid " + history->get_current_action_name());
	} else {
		_fail("Nothing to redo.");
	}
}

void AgentServer::_cmd_save(const Dictionary &p_args) {
	Node *node = _node(p_args);
	if (node == nullptr) {
		return;
	}
	Ref<PackedScene> scene;
	scene.instantiate();
	Error error = scene->pack(node);
	if (error == OK) {
		error = ResourceSaver::save(scene, p_args["path"]);
	}
	if (error != OK) {
		_fail("Cannot save: " + String(error_names[error]) + ".");
		return;
	}
	Dictionary out;
	out["path"] = p_args["path"];
	out["nodes"] = scene->get_state()->get_node_count();
	_reply(out);
}

void AgentServer::_cmd_open(const Dictionary &p_args) {
	history->clear_history();
	const Error error = _tree()->change_scene_to_file(p_args["path"]);
	if (error != OK) {
		_fail("Cannot open: " + String(error_names[error]) + ".");
		return;
	}
	waiting = WAIT_FRAMES;
	frames_left = 3;
}

void AgentServer::_cmd_reload(const Dictionary &p_args) {
	const String path = p_args["path"];
	const Ref<Script> script = ResourceLoader::load(path);
	if (script.is_null()) {
		_fail(path + " is not a script.");
		return;
	}
	const String old = script->get_source_code();
	Error error = OK;
	const String source = FileAccess::get_file_as_string(path, &error);
	if (error == OK) {
		script->set_source_code(source);
		error = script->reload(true);
		if (error != OK) {
			script->set_source_code(old);
			script->reload(true);
		}
	}
	if (error != OK) {
		_fail("The script has errors, so the old one stays.");
		return;
	}
	_reply(true);
}

//// Playing ////

void AgentServer::_press(int p_frame, const Ref<InputEvent> &p_event) {
	Press press;
	press.frame = p_frame;
	press.event = p_event;
	presses.push_back(press);
	frames_left = MAX(frames_left, p_frame + 3);
}

static bool _read_point(const Variant &p_value, Point2 &r_point) {
	if (!p_value.is_array() || Array(p_value).size() != 2) {
		return false;
	}
	const Array list = p_value;
	r_point = Point2(list[0], list[1]);
	return true;
}

void AgentServer::_cmd_input(const Dictionary &p_args) {
	presses.clear();
	press_frame = 0;
	frames_left = 0;
	const int hold = MAX(2, int(double(p_args.get("hold", 0.0)) * MAX(10.0, Engine::get_singleton()->get_frames_per_second())));
	const bool touch = p_args.get("touch", false);
	const Transform2D to_window = _tree()->get_root()->get_final_transform();

	LocalVector<Point2> points;
	if (p_args.has("tap")) {
		Point2 point;
		if (!_read_point(p_args["tap"], point)) {
			Node *node = _node(p_args, "tap");
			if (node == nullptr) {
				return;
			}
			Rect2 rect;
			if (!_place_on_screen(node, rect)) {
				_fail("It is not on the screen.");
				return;
			}
			point = rect.get_center();
		}
		points.push_back(point);
	} else if (p_args.has("drag")) {
		const Array list = p_args["drag"];
		for (const Variant &item : list) {
			Point2 point;
			if (!_read_point(item, point)) {
				_fail("drag needs points like [[10, 20], [300, 20]].");
				return;
			}
			points.push_back(point);
		}
		if (points.size() < 2) {
			_fail("drag needs two points or more.");
			return;
		}
	}
	if (!points.is_empty()) {
		// Down at the first point, along the others in small steps, and up at the last.
		LocalVector<Point2> way;
		way.push_back(points[0]);
		for (uint32_t i = 1; i < points.size(); i++) {
			for (int step = 1; step <= 8; step++) {
				way.push_back(points[i - 1].lerp(points[i], step / 8.0));
			}
		}
		for (Point2 &point : way) {
			point = to_window.xform(point);
		}
		const int up_at = way.size() > 1 ? way.size() + hold : hold;
		if (touch) {
			for (int down = 1; down >= 0; down--) {
				Ref<InputEventScreenTouch> event;
				event.instantiate();
				event->set_pressed(down == 1);
				event->set_position(down == 1 ? way[0] : way[way.size() - 1]);
				_press(down == 1 ? 0 : up_at, event);
			}
		} else {
			Ref<InputEventMouseMotion> hover;
			hover.instantiate();
			hover->set_position(way[0]);
			hover->set_global_position(way[0]);
			_press(0, hover);
			for (int down = 1; down >= 0; down--) {
				Ref<InputEventMouseButton> event;
				event.instantiate();
				event->set_button_index(MouseButton::LEFT);
				event->set_button_mask(down == 1 ? MouseButtonMask::LEFT : MouseButtonMask::NONE);
				event->set_pressed(down == 1);
				event->set_position(down == 1 ? way[0] : way[way.size() - 1]);
				event->set_global_position(event->get_position());
				_press(down == 1 ? 0 : up_at, event);
			}
		}
		for (uint32_t i = 1; i < way.size(); i++) {
			if (touch) {
				Ref<InputEventScreenDrag> event;
				event.instantiate();
				event->set_position(way[i]);
				event->set_relative(way[i] - way[i - 1]);
				_press(i, event);
			} else {
				Ref<InputEventMouseMotion> event;
				event.instantiate();
				event->set_position(way[i]);
				event->set_global_position(way[i]);
				event->set_relative(way[i] - way[i - 1]);
				event->set_button_mask(MouseButtonMask::LEFT);
				_press(i, event);
			}
		}
	}
	if (p_args.has("key")) {
		const Vector<String> parts = String(p_args["key"]).split("+");
		const Key key = find_keycode(parts[parts.size() - 1]);
		if (key == Key::NONE) {
			_fail("No key \"" + String(p_args["key"]) + "\".");
			return;
		}
		for (int down = 1; down >= 0; down--) {
			Ref<InputEventKey> event;
			event.instantiate();
			event->set_keycode(key);
			event->set_physical_keycode(key);
			event->set_pressed(down == 1);
			for (int i = 0; i < parts.size() - 1; i++) {
				const String modifier = parts[i].to_lower();
				event->set_ctrl_pressed(event->is_ctrl_pressed() || modifier == "ctrl");
				event->set_shift_pressed(event->is_shift_pressed() || modifier == "shift");
				event->set_alt_pressed(event->is_alt_pressed() || modifier == "alt");
			}
			_press(down == 1 ? 0 : hold, event);
		}
	}
	if (p_args.has("action")) {
		for (int down = 1; down >= 0; down--) {
			Ref<InputEventAction> event;
			event.instantiate();
			event->set_action(p_args["action"]);
			event->set_pressed(down == 1);
			_press(down == 1 ? 0 : hold, event);
		}
	}
	if (p_args.has("text")) {
		const String text = p_args["text"];
		for (int i = 0; i < text.length(); i++) {
			for (int down = 1; down >= 0; down--) {
				Ref<InputEventKey> event;
				event.instantiate();
				event->set_unicode(text[i]);
				event->set_pressed(down == 1);
				_press(i * 2 + 1 - down, event);
			}
		}
	}
	if (presses.is_empty()) {
		_fail("Say what to do: tap, drag, key, action or text.");
		return;
	}
	waiting = WAIT_FRAMES;
}

void AgentServer::_cmd_wait(const Dictionary &p_args) {
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (p_args.has("until")) {
		code = _compile("return " + String(p_args["until"]).strip_edges());
		if (code.is_null()) {
			return;
		}
		waiting = WAIT_UNTIL;
		give_up_at = now + uint64_t(double(p_args.get("timeout", 20.0)) * 1000.0);
	} else if (p_args.has("seconds")) {
		waiting = WAIT_TIME;
		finish_at = now + uint64_t(double(p_args["seconds"]) * 1000.0);
	} else {
		presses.clear();
		waiting = WAIT_FRAMES;
		frames_left = MAX(1, int(p_args.get("frames", 1)));
	}
}

void AgentServer::_cmd_look(const Dictionary &p_args) {
	if (DisplayServer::get_singleton()->get_name() == "headless") {
		_fail("This game runs without pictures. Start it with a screen.");
		return;
	}
	look = p_args;
	if (p_args.has("node")) {
		Node *node = _node(p_args);
		if (node == nullptr) {
			return;
		}
		Rect2 rect;
		if (!_place_on_screen(node, rect) || !rect.has_area()) {
			_fail("It is not on the screen. See check with node.");
			return;
		}
		look["rect"] = varray(rect.position.x, rect.position.y, rect.size.x, rect.size.y);
	}
	// Changes made just before must be drawn first.
	waiting = WAIT_LOOK;
	frames_left = 2;
}

void AgentServer::_take_picture() {
	Window *root = _tree()->get_root();
	Ref<Image> image = root->get_texture()->get_image();
	if (image.is_null() || image->is_empty()) {
		_fail("There is no picture yet.");
		return;
	}
	if (look.has("rect")) {
		const Array list = look["rect"];
		if (list.size() != 4) {
			_fail("rect needs [x, y, width, height].");
			return;
		}
		Rect2 rect = root->get_final_transform().xform(Rect2(list[0], list[1], list[2], list[3]).grow(4));
		rect = rect.intersection(Rect2(Point2(), image->get_size()));
		if (rect.size.x < 1 || rect.size.y < 1) {
			_fail("That is outside the screen.");
			return;
		}
		image = image->get_region(Rect2i(rect));
	}
	const int width = look.get("width", 0);
	if (width > 0 && width < image->get_width()) {
		image->resize(width, MAX(1, image->get_height() * width / image->get_width()), Image::INTERPOLATE_LANCZOS);
	}
	const Error error = image->save_png(look["path"]);
	if (error != OK) {
		_fail("Cannot save the picture: " + String(error_names[error]) + ".");
		return;
	}
	Dictionary out;
	out["path"] = look["path"];
	out["size"] = varray(image->get_width(), image->get_height());
	_reply(out);
}

//// Checking ////

static void _problem(Array &r_problems, const String &p_what, const Node *p_node, const String &p_detail = "") {
	Dictionary d;
	d["problem"] = p_what;
	d["node"] = String(p_node->get_path());
	if (!p_detail.is_empty()) {
		d["detail"] = p_detail;
	}
	r_problems.push_back(d);
}

void AgentServer::_check_node(Node *p_node, const Rect2 &p_screen, Array &r_problems, LocalVector<Control *> &r_buttons) {
	Control *control = Object::cast_to<Control>(p_node);
	if (control != nullptr && control->is_visible_in_tree()) {
		Rect2 rect;
		_place_on_screen(control, rect);
		Label *label = Object::cast_to<Label>(control);
		const BaseButton *button = Object::cast_to<BaseButton>(control);
		const Variant text = control->get("text");
		const bool has_text = text.get_type() == Variant::STRING && !String(text).is_empty();

		// What scrolls or clips may lie outside on purpose.
		bool clipped = false;
		PanelContainer *box = nullptr;
		for (Node *up = control->get_parent(); up != nullptr; up = up->get_parent()) {
			Control *above = Object::cast_to<Control>(up);
			clipped = clipped || Object::cast_to<ScrollContainer>(up) != nullptr || (above != nullptr && above->is_clipping_contents());
			if (box == nullptr) {
				box = Object::cast_to<PanelContainer>(up);
			}
		}
		if ((has_text || button != nullptr) && !clipped && control->get_viewport() == _tree()->get_root()) {
			if (!p_screen.grow(2).encloses(rect)) {
				_problem(r_problems, "off screen", control, vformat("%s, the screen is %s", rect, p_screen));
			}
			if (box != nullptr) {
				const Ref<StyleBox> style = box->get_theme_stylebox(SNAME("panel"));
				Rect2 inside(Point2(), box->get_size());
				inside = inside.grow_individual(-style->get_margin(SIDE_LEFT), -style->get_margin(SIDE_TOP), -style->get_margin(SIDE_RIGHT), -style->get_margin(SIDE_BOTTOM));
				inside = box->get_global_transform_with_canvas().xform(inside);
				if (!inside.grow(2).encloses(rect)) {
					_problem(r_problems, "outside its box", control, vformat("%s, the box %s has room for %s", rect, box->get_path(), inside));
				}
			}
		}
		if (label != nullptr && has_text && !label->is_clipping_text() && label->get_text_overrun_behavior() == TextServer::OVERRUN_NO_TRIMMING) {
			const float height = float(label->get_line_count()) * float(label->call("get_line_height"));
			if (height > label->get_size().y + 2 && label->get_visible_ratio() >= 1.0) {
				_problem(r_problems, "text does not fit", control, vformat("%d lines need %d pixels, it has %d", label->get_line_count(), height, label->get_size().y));
			}
		}
		if (button != nullptr && !button->is_disabled() && control->get_mouse_filter() != Control::MOUSE_FILTER_IGNORE) {
			r_buttons.push_back(control);
		}
	}
	static const struct {
		const char *type;
		const char *property;
		const char *problem;
	} needed[] = {
		{ "TextureRect", "texture", "no picture" },
		{ "Sprite2D", "texture", "no picture" },
		{ "Sprite3D", "texture", "no picture" },
		{ "MeshInstance3D", "mesh", "no model" },
		{ "MeshInstance2D", "mesh", "no model" },
		{ "MultiMeshInstance3D", "multimesh", "no model" },
		{ "CollisionShape3D", "shape", "no shape" },
		{ "CollisionShape2D", "shape", "no shape" },
	};
	for (const auto &need : needed) {
		if (p_node->is_class(need.type) && p_node->get(need.property).get_validated_object() == nullptr) {
			_problem(r_problems, need.problem, p_node);
		}
	}
}

Array AgentServer::_why_unseen(Node *p_node) {
	Array why;
	for (Node *up = p_node; up != nullptr; up = up->get_parent()) {
		bool valid = false;
		const Variant visible = up->get("visible", &valid);
		if (valid && !visible.booleanize()) {
			why.push_back((up == p_node ? String("It is hidden") : String(up->get_path()) + " above it is hidden") + " (visible is false).");
		}
		const CanvasItem *item = Object::cast_to<CanvasItem>(up);
		if (item != nullptr && (item->get_modulate().a < 0.02 || (up == p_node && item->get_self_modulate().a < 0.02))) {
			why.push_back(String(up->get_path()) + " is see-through (modulate).");
		}
	}
	Rect2 rect;
	const Rect2 screen = p_node->get_viewport()->get_visible_rect();
	if (_place_on_screen(p_node, rect)) {
		const Control *control = Object::cast_to<Control>(p_node);
		if (control != nullptr && !control->get_size().is_zero_approx() && !rect.has_area()) {
			why.push_back("Its scale is zero.");
		} else if (control != nullptr && !rect.has_area()) {
			why.push_back("Its size is zero.");
		}
		if (!screen.intersects(rect.has_area() ? rect : rect.grow(1))) {
			why.push_back(vformat("It is off the screen: %s, the screen is %s.", rect, screen));
		}
	} else if (p_node->is_class("Node3D")) {
		Object *camera = p_node->get_viewport()->call("get_camera_3d");
		why.push_back(camera == nullptr ? "No 3D camera is in use." : "It is behind the camera, or partly behind it.");
	}
	if (p_node->is_class("Node3D")) {
		const Transform3D at = p_node->get("global_transform");
		if (Math::is_zero_approx(at.basis.determinant())) {
			why.push_back("Its scale is zero.");
		}
	}
	LocalVector<Control *> buttons;
	Array problems;
	_check_node(p_node, screen, problems, buttons);
	for (const Variant &problem : problems) {
		why.push_back(Dictionary(problem)["problem"]);
	}
	return why;
}

void AgentServer::_check_scripts(const String &p_dir, Array &r_problems, int &r_count) {
	const Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null() || dir->file_exists(".gdignore")) {
		return;
	}
	for (const String &name : dir->get_directories()) {
		if (!name.begins_with(".")) {
			_check_scripts(p_dir.path_join(name), r_problems, r_count);
		}
	}
	for (const String &name : dir->get_files()) {
		if (name.has_extension("gd")) {
			const String path = p_dir.path_join(name);
			r_count++;
			int64_t before = 0;
			{
				MutexLock lock(notes_mutex);
				before = last_note;
			}
			const Ref<Script> script = ResourceLoader::load(path, "", ResourceFormatLoader::CACHE_MODE_IGNORE);
			if (script.is_null() || script->reload(true) != OK) {
				Dictionary d;
				d["problem"] = "script error";
				d["file"] = path;
				d["errors"] = _notes_since(before, 10);
				r_problems.push_back(d);
			}
		}
	}
}

void AgentServer::_cmd_check(const Dictionary &p_args) {
	Dictionary out;
	Array problems;
	if (p_args.get("scripts", false)) {
		int count = 0;
		_check_scripts("res://", problems, count);
		// The problems hold the errors already.
		MutexLock lock(notes_mutex);
		notes_at_start = last_note;
		out["scripts"] = count;
	} else if (p_args.has("node")) {
		Node *node = _node(p_args);
		if (node == nullptr) {
			return;
		}
		out["node"] = _summary(node);
		out["unseen_because"] = _why_unseen(node);
		_reply(out);
		return;
	} else {
		Window *root = _tree()->get_root();
		const Rect2 screen = root->get_visible_rect();
		LocalVector<Control *> buttons;
		LocalVector<Node *> todo;
		todo.push_back(root);
		bool in_3d = false;
		for (uint32_t i = 0; i < todo.size(); i++) {
			_check_node(todo[i], screen, problems, buttons);
			in_3d = in_3d || (todo[i]->is_class("GeometryInstance3D") && todo[i]->get_viewport() == root);
			for (int c = 0; c < todo[i]->get_child_count(false); c++) {
				todo.push_back(todo[i]->get_child(c, false));
			}
		}
		for (uint32_t a = 0; a < buttons.size() && a < 300; a++) {
			for (uint32_t b = a + 1; b < buttons.size() && b < 300; b++) {
				Rect2 one;
				Rect2 two;
				_place_on_screen(buttons[a], one);
				_place_on_screen(buttons[b], two);
				if (buttons[a]->get_canvas_layer_node() == buttons[b]->get_canvas_layer_node() && one.grow(-2).intersects(two.grow(-2)) && !buttons[a]->is_ancestor_of(buttons[b])) {
					_problem(problems, "buttons overlap", buttons[a], String(buttons[b]->get_path()));
				}
			}
		}
		if (in_3d && root->call("get_camera_3d").get_validated_object() == nullptr) {
			_problem(problems, "no 3D camera is in use", root);
		}
		out["nodes"] = todo.size();
	}
	out["problems"] = problems;
	_reply(out);
}

void AgentServer::_cmd_log(const Dictionary &p_args) {
	_reply(_notes_since(p_args.get("since", 0), p_args.get("limit", 50)));
}

void AgentServer::_cmd_perf(const Dictionary &p_args) {
	const Performance *performance = Performance::get_singleton();
	Dictionary out;
	for (int i = 0; i < Performance::MONITOR_MAX; i++) {
		const double value = performance->get_monitor(Performance::Monitor(i));
		if (value != 0.0) {
			out[performance->get_monitor_name(Performance::Monitor(i))] = value;
		}
	}
	out["renderer"] = OS::get_singleton()->get_current_rendering_method();
	_reply(out);
}

void AgentServer::_cmd_quit(const Dictionary &p_args) {
	_reply(true);
	_tree()->quit();
}
