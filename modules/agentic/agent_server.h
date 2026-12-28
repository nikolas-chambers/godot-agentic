/**************************************************************************/
/*  agent_server.h                                                        */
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

#pragma once

#include "core/error/error_macros.h"
#include "core/input/input_event.h"
#include "core/io/stream_peer_tcp.h"
#include "core/io/tcp_server.h"
#include "core/object/undo_redo.h"
#include "core/os/mutex.h"
#include "core/templates/local_vector.h"

class Control;
class Node;
class SceneTree;

// Lets an AI agent look into and control a running game.
// Listens on this computer only, and only when GODOT_AGENT_PORT and GODOT_AGENT_TOKEN are set.
// One JSON request per line, one JSON reply per line. COMMANDS in the .cpp is the full list.
class AgentServer : public Object {
	GDCLASS(AgentServer, Object);

public:
	typedef void (AgentServer::*Handler)(const Dictionary &);

	struct Command {
		const char *name;
		const char *params;
		const char *help;
		Handler handler;
	};

private:
	static AgentServer *singleton;
	static const Command COMMANDS[];

	Ref<TCPServer> server;
	Ref<StreamPeerTCP> client;
	String token;
	bool trusted = false;
	Vector<uint8_t> inbox;

	UndoRedo *history = nullptr;

	// Errors and warnings, newest last. Repeats are counted instead of stored.
	struct Note {
		int64_t id = 0;
		int count = 1;
		String kind;
		String text;
		String where;
	};
	Mutex notes_mutex;
	LocalVector<Note> notes;
	int64_t last_note = 0;
	int64_t notes_at_start = 0;
	ErrorHandlerList error_handler;

	// The request being answered. It may take many frames.
	enum Waiting {
		WAIT_NOTHING,
		WAIT_FRAMES,
		WAIT_TIME,
		WAIT_UNTIL,
		WAIT_CODE,
		WAIT_LOOK,
	};
	bool busy = false;
	Variant request_id;
	Waiting waiting = WAIT_NOTHING;
	int frames_left = 0;
	uint64_t finish_at = 0;
	uint64_t give_up_at = 0;
	Ref<RefCounted> code;
	Ref<RefCounted> code_state;
	bool sized = false;
	Dictionary look;
	struct Press {
		int frame = 0;
		Ref<InputEvent> event;
	};
	LocalVector<Press> presses;
	int press_frame = 0;

	static void _poll_static();
	static void _on_error(void *p_self, const char *p_func, const char *p_file, int p_line, const char *p_error, const char *p_message, bool p_editor_notify, ErrorHandlerType p_type);

	void _poll();
	void _read();
	void _handle(const String &p_line);
	void _continue();
	void _reply(const Variant &p_result);
	void _fail(const String &p_why);
	void _send(const Dictionary &p_reply);
	Array _notes_since(int64_t p_id, int p_limit);

	SceneTree *_tree() const;
	Node *_scene() const;
	Object *_target(const Dictionary &p_args, const String &p_key = "node");
	Node *_node(const Dictionary &p_args, const String &p_key = "node");
	Ref<RefCounted> _compile(const String &p_body);
	bool _read_values(Object *p_object, const Dictionary &p_values, LocalVector<Variant> &r_values);
	bool _place_on_screen(Node *p_node, Rect2 &r_rect) const;
	void _code_done(const Variant &p_result);
	void _run_code(const String &p_body, const Dictionary &p_args);
	void _press(int p_frame, const Ref<InputEvent> &p_event);
	void _take_picture();
	void _check_node(Node *p_node, const Rect2 &p_screen, Array &r_problems, LocalVector<Control *> &r_buttons);
	Array _why_unseen(Node *p_node);
	void _check_scripts(const String &p_dir, Array &r_problems, int &r_count);

	static Variant _describe(const Variant &p_value, int p_depth = 0);
	static Variant _understand(const Variant &p_value, Variant::Type p_type, String &r_error);
	Dictionary _summary(Node *p_node) const;
	Dictionary _branch(Node *p_node, int p_depth) const;

	void _cmd_help(const Dictionary &p_args);
	void _cmd_find(const Dictionary &p_args);
	void _cmd_tree(const Dictionary &p_args);
	void _cmd_get(const Dictionary &p_args);
	void _cmd_api(const Dictionary &p_args);
	void _cmd_set(const Dictionary &p_args);
	void _cmd_call(const Dictionary &p_args);
	void _cmd_eval(const Dictionary &p_args);
	void _cmd_run(const Dictionary &p_args);
	void _cmd_add(const Dictionary &p_args);
	void _cmd_remove(const Dictionary &p_args);
	void _cmd_undo(const Dictionary &p_args);
	void _cmd_redo(const Dictionary &p_args);
	void _cmd_save(const Dictionary &p_args);
	void _cmd_open(const Dictionary &p_args);
	void _cmd_reload(const Dictionary &p_args);
	void _cmd_input(const Dictionary &p_args);
	void _cmd_wait(const Dictionary &p_args);
	void _cmd_look(const Dictionary &p_args);
	void _cmd_check(const Dictionary &p_args);
	void _cmd_log(const Dictionary &p_args);
	void _cmd_perf(const Dictionary &p_args);
	void _cmd_quit(const Dictionary &p_args);

public:
	static void start_if_asked();
	static void stop();

	~AgentServer();
};
