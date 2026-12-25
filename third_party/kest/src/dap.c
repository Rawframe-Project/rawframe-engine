#include "dap.h"

#include <stdlib.h>
#include <string.h>

#include "wire.h"

// What the adapter keeps between messages: its own count of what it has sent,
// where it writes, the program once it is launched, and the two files the
// program writes into and the machine says what went wrong into, each read
// back from where it was last read to and handed to the editor as output.
typedef struct {
    FILE *out;
    uint32_t sent;
    const char *library;
    KestHostMaker make;
    KestBuild *build;
    KestHost *host;
    KestRuntime *runtime;
    KestDebugger debugger;
    bool debugging;
    int32_t entry;
    FILE *wrote;
    FILE *nothing;
    long read_to;
    bool over;
    int exit_code;
} Adapter;

static void send(Adapter *adapter, KestWireSaid *said) {
    if (said->broke) {
        kest_wire_let_go(said);
        return;
    }
    kest_wire_send(adapter->out, said->bytes, said->used);
    kest_wire_let_go(said);
}

// A command's name as it can be written back with no escaping and no memory,
// or the empty one: every name the protocol has is short and plain.
static const char *plain_name(const KestJson *command, int *length) {
    *length = 0;
    if (command == NULL || command->kind != KEST_JSON_TEXT ||
        command->length > 64) {
        return "";
    }
    for (size_t i = 0; i < command->length; i++) {
        char c = command->text[i];
        if (c < ' ' || c > '~' || c == '"' || c == '\\') {
            return "";
        }
    }
    *length = (int)command->length;
    return command->text;
}

// The reply to a request when there was no memory to write the one it was
// owed: refused, so the editor is not left waiting, and written where no
// memory is needed.
// The `seq` a reply names as the request it answers. One that is not a whole
// number in range is answered as 0, the way a request with none is: a cast of
// it was undefined.
static unsigned request_seq(const KestJson *request) {
    uint32_t seq = 0;
    if (!kest_wire_count(kest_wire_member(request, "seq"), &seq)) {
        return 0;
    }
    return (unsigned)seq;
}

static void answer_without_room(Adapter *adapter, const KestJson *request) {
    int length = 0;
    const char *name =
        plain_name(kest_wire_member(request, "command"), &length);
    char said[384];
    int written =
        snprintf(said, sizeof said,
                 "{\"seq\":%u,\"type\":\"response\",\"request_seq\":%u,"
                 "\"success\":false,\"command\":\"%.*s\",\"message\":"
                 "\"" KEST_STARVED_CODE ": " KEST_STARVED_SAYS "\"}",
                 ++adapter->sent, request_seq(request), length, name);
    if (written > 0 && (size_t)written < sizeof said) {
        kest_wire_send(adapter->out, said, (size_t)written);
    }
}

// A message that could not be read cannot be answered, because a reply names
// the request it answers and that is in what was not read. What is left is to
// tell the person at the editor, in the console, written where no memory is
// needed.
static void unread(Adapter *adapter, const char *why) {
    char said[384];
    int written = snprintf(
        said, sizeof said,
        "{\"seq\":%u,\"type\":\"event\",\"event\":\"output\",\"body\":{"
        "\"category\":\"important\",\"output\":\"%s\\n\"}}",
        ++adapter->sent, why);
    if (written > 0 && (size_t)written < sizeof said) {
        kest_wire_send(adapter->out, said, (size_t)written);
    }
}

// A reply to one request, with what goes in its body already written as JSON,
// or NULL for none.
static void answer(Adapter *adapter, const KestJson *request, bool success,
                   const char *message, const char *body) {
    const KestJson *command = kest_wire_member(request, "command");
    KestWireSaid said = {0};
    kest_wire_sayf(&said,
                   "{\"seq\":%u,\"type\":\"response\",\"request_seq\":%u,"
                   "\"success\":%s,\"command\":",
                   ++adapter->sent, request_seq(request),
                   success ? "true" : "false");
    kest_wire_escaped(&said, command == NULL ? "" : command->text,
                      command == NULL ? 0 : command->length);
    if (message != NULL) {
        kest_wire_say(&said, ",\"message\":");
        kest_wire_text(&said, message);
    }
    if (body != NULL) {
        kest_wire_say(&said, ",\"body\":");
        kest_wire_say(&said, body);
    }
    kest_wire_char(&said, '}');
    if (said.broke) {
        kest_wire_let_go(&said);
        answer_without_room(adapter, request);
        return;
    }
    send(adapter, &said);
}

static void event(Adapter *adapter, const char *name, const char *body) {
    KestWireSaid said = {0};
    kest_wire_sayf(
        &said, "{\"seq\":%u,\"type\":\"event\",\"event\":", ++adapter->sent);
    kest_wire_text(&said, name);
    if (body != NULL) {
        kest_wire_say(&said, ",\"body\":");
        kest_wire_say(&said, body);
    }
    kest_wire_char(&said, '}');
    send(adapter, &said);
}

// Words for the editor's console, in the category it shows them under.
static void output(Adapter *adapter, const char *category, const char *text,
                   size_t length) {
    if (length == 0) {
        return;
    }
    KestWireSaid said = {0};
    kest_wire_say(&said, "{\"category\":");
    kest_wire_text(&said, category);
    kest_wire_say(&said, ",\"output\":");
    kest_wire_escaped(&said, text, length);
    kest_wire_char(&said, '}');
    if (!said.broke) {
        event(adapter, "output", said.bytes);
    }
    kest_wire_let_go(&said);
}

// Everything written into a file since it was last read, handed over as
// output, and the file left where the next write goes.
static void relay(Adapter *adapter, FILE *from, long *read_to,
                  const char *category) {
    if (from == NULL) {
        return;
    }
    fflush(from);
    if (fseek(from, 0, SEEK_END) != 0) {
        return;
    }
    long end = ftell(from);
    if (end <= *read_to) {
        return;
    }
    size_t many = (size_t)(end - *read_to);
    char *bytes = malloc(many);
    if (bytes == NULL || fseek(from, *read_to, SEEK_SET) != 0) {
        free(bytes);
        return;
    }
    size_t got = fread(bytes, 1, many, from);
    output(adapter, category, bytes, got);
    free(bytes);
    *read_to = end;
    fseek(from, 0, SEEK_END);
}

// What happened when the machine was let go, told to the editor: where it
// stopped and why, or that the program is over and how.
static void after(Adapter *adapter, KestDebugState state, const char *why) {
    relay(adapter, adapter->wrote, &adapter->read_to, "stdout");
    if (state == KEST_DEBUG_STOPPED) {
        char body[160];
        snprintf(
            body, sizeof body,
            "{\"reason\":\"%s\",\"threadId\":1,\"allThreadsStopped\":true}",
            why);
        event(adapter, "stopped", body);
        return;
    }
    if (state == KEST_DEBUG_FAILED) {
        // What the machine said about why, which the words say to a person
        // at a terminal and the editor shows on its console.
        FILE *report = kest_scratch_file();
        if (report != NULL) {
            long nothing_read = 0;
            kest_report(adapter->runtime, report, KEST_FORM_TEXT);
            relay(adapter, report, &nothing_read, "stderr");
            fclose(report);
        }
        adapter->exit_code = 1;
    }
    // What `main` answered is the program's exit status, as it is at a
    // terminal.
    if (state == KEST_DEBUG_FINISHED &&
        kest_frame_gives(adapter->runtime, adapter->entry) != NULL) {
        adapter->exit_code = (int)adapter->debugger.answer[0].integer;
    }
    char body[64];
    snprintf(body, sizeof body, "{\"exitCode\":%d}", adapter->exit_code);
    event(adapter, "exited", body);
    event(adapter, "terminated", NULL);
}

// Releases every resource held for one launched program and resets the session
// fields so a relaunch or shutdown never leaks or carries over stale state.
static void clear_session(Adapter *adapter) {
    if (adapter->debugging) {
        kest_debugger_close(&adapter->debugger);
        adapter->debugging = false;
    }
    memset(&adapter->debugger, 0, sizeof adapter->debugger);
    if (adapter->runtime != NULL) {
        kest_runtime_free(adapter->runtime);
        adapter->runtime = NULL;
    }
    if (adapter->build != NULL) {
        kest_build_free(adapter->build);
        adapter->build = NULL;
    }
    if (adapter->host != NULL) {
        kest_host_free(adapter->host);
        adapter->host = NULL;
    }
    if (adapter->wrote != NULL) {
        fclose(adapter->wrote);
        adapter->wrote = NULL;
    }
    if (adapter->nothing != NULL) {
        fclose(adapter->nothing);
        adapter->nothing = NULL;
    }
    adapter->entry = 0;
    adapter->read_to = 0;
    adapter->exit_code = 0;
}

// The program the editor named, built the way `kest debug` builds one -- every
// call a call, so a frame stands for every body the program wrote -- and a
// machine started on it with the command line's own host. Answers why not, or
// NULL.
static const char *launch(Adapter *adapter, const char *program,
                          FILE *diagnostics) {
    clear_session(adapter);
    char *paths[1] = {(char *)program};
    adapter->build = kest_build_open(adapter->library, paths, 1, 0);
    if (adapter->build == NULL) {
        return "there is not enough memory to read the program";
    }
    kest_build_calls_as_written(adapter->build);
    if (!kest_build_emit(adapter->build)) {
        kest_build_report(adapter->build, diagnostics, KEST_FORM_TEXT);
        clear_session(adapter);
        return "the program does not compile";
    }
    adapter->wrote = kest_scratch_file();
    adapter->nothing = kest_scratch_file();
    if (adapter->wrote == NULL || adapter->nothing == NULL) {
        clear_session(adapter);
        return "there is nowhere to put what the program writes";
    }
    adapter->host = adapter->make(adapter->wrote, adapter->nothing);
    if (adapter->host == NULL) {
        clear_session(adapter);
        return "there is not enough memory for a host";
    }
    adapter->runtime = kest_start(adapter->build, adapter->host, NULL);
    if (adapter->runtime == NULL) {
        kest_build_report(adapter->build, diagnostics, KEST_FORM_TEXT);
        clear_session(adapter);
        return "the program did not start";
    }
    if (!kest_entry(adapter->runtime,
                    kest_build_name(adapter->build, KEST_MAIN),
                    &adapter->entry)) {
        clear_session(adapter);
        return "this program has no `main` to run";
    }
    kest_debugger_open(&adapter->debugger, adapter->build, adapter->runtime,
                       NULL);
    adapter->debugging = true;
    return NULL;
}

static void breakpoints(Adapter *adapter, const KestJson *request) {
    const KestJson *arguments = kest_wire_member(request, "arguments");
    const KestJson *path = kest_wire_down(arguments, "source", "path");
    const KestJson *wanted = kest_wire_member(arguments, "breakpoints");
    KestWireSaid said = {0};
    kest_wire_say(&said, "{\"breakpoints\":[");
    const char *file =
        path != NULL && path->kind == KEST_JSON_TEXT ? path->text : NULL;
    // The editor sends a file's whole list every time, so what was there
    // before is taken out first.
    if (adapter->debugging && file != NULL) {
        kest_debugger_unbreak(&adapter->debugger, file);
    }
    for (uint32_t i = 0;
         wanted != NULL && wanted->kind == KEST_JSON_LIST && i < wanted->count;
         i++) {
        const KestJson *line = kest_wire_member(wanted->items[i], "line");
        // Line 0 is no line, which is what one out of range is refused as.
        uint32_t at = 0;
        if (!kest_wire_count(line, &at)) {
            at = 0;
        }
        bool put = adapter->debugging && file != NULL &&
                   kest_debugger_break(&adapter->debugger, file, at) > 0;
        kest_wire_sayf(&said, "%s{\"verified\":%s,\"line\":%u}",
                       i == 0 ? "" : ",", put ? "true" : "false", at);
    }
    kest_wire_say(&said, "]}");
    answer(adapter, request, !said.broke, NULL, said.bytes);
    kest_wire_let_go(&said);
}

// The last piece of a path, which is what an editor puts on a tab.
static const char *last_piece(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    if (back != NULL && (slash == NULL || back > slash)) {
        slash = back;
    }
    return slash == NULL ? path : slash + 1;
}

// The frames, innermost first, which is the order an editor lists them in. A
// frame's number is how deep it is plus one, so nought is never one, and it is
// also the number its locals are asked for by.
static void stack(Adapter *adapter, const KestJson *request) {
    KestWireSaid said = {0};
    uint32_t deep =
        adapter->debugging ? kest_debugger_frames(&adapter->debugger) : 0;
    kest_wire_say(&said, "{\"stackFrames\":[");
    for (uint32_t i = deep; i > 0; i--) {
        const char *body = NULL;
        const char *path = NULL;
        uint32_t line = 0;
        uint32_t column = 0;
        if (!kest_debugger_frame(&adapter->debugger, i - 1, &body, &path, &line,
                                 &column)) {
            continue;
        }
        kest_wire_sayf(&said, "%s{\"id\":%u,\"name\":", i == deep ? "" : ",",
                       i);
        kest_wire_text(&said, body == NULL ? "?" : body);
        if (path != NULL) {
            kest_wire_say(&said, ",\"source\":{\"name\":");
            kest_wire_text(&said, last_piece(path));
            kest_wire_say(&said, ",\"path\":");
            kest_wire_text(&said, path);
            kest_wire_char(&said, '}');
        }
        kest_wire_sayf(&said, ",\"line\":%u,\"column\":%u}", line, column);
    }
    kest_wire_sayf(&said, "],\"totalFrames\":%u}", deep);
    answer(adapter, request, !said.broke, NULL, said.bytes);
    kest_wire_let_go(&said);
}

// A frame a request names, counted from 1, and 0 for none: a number that is
// not one is no frame.
static unsigned frame_named(const KestJson *json) {
    uint32_t frame = 0;
    if (!kest_wire_count(json, &frame)) {
        return 0;
    }
    return (unsigned)frame;
}

static void scopes(Adapter *adapter, const KestJson *request) {
    const KestJson *frame = kest_wire_down(request, "arguments", "frameId");
    char body[160];
    snprintf(body, sizeof body,
             "{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":%u,"
             "\"expensive\":false}]}",
             frame_named(frame));
    answer(adapter, request, true, NULL, body);
}

// What a body called its slots and what is in them. A value wider than a slot
// is said at its first slot, the way `kest debug` says it.
// A piece of text as the value of a local, between the quotes the language
// writes it in, as long as it is. No room for it is a reply that breaks, which
// the editor is answered for the way any other is.
static void quoted_text(KestWireSaid *said, const char *text, uint32_t length) {
    char *quoted = malloc((size_t)length + 2);
    if (quoted == NULL) {
        said->broke = true;
        return;
    }
    quoted[0] = '"';
    memcpy(quoted + 1, text, length);
    quoted[(size_t)length + 1] = '"';
    kest_wire_escaped(said, quoted, (size_t)length + 2);
    free(quoted);
}

static void variables(Adapter *adapter, const KestJson *request) {
    const KestJson *which =
        kest_wire_down(request, "arguments", "variablesReference");
    uint32_t frame = frame_named(which);
    KestWireSaid said = {0};
    kest_wire_say(&said, "{\"variables\":[");
    if (adapter->debugging && frame > 0 &&
        frame <= kest_debugger_frames(&adapter->debugger)) {
        uint32_t deep = frame - 1;
        uint16_t wide = kest_debugger_wide(&adapter->debugger, deep);
        bool first = true;
        for (uint16_t slot = 0; slot < wide;) {
            char value[256];
            uint16_t slots = 1;
            const char *text = NULL;
            uint32_t length = 0;
            const char *name =
                kest_debugger_local(&adapter->debugger, deep, slot, value,
                                    sizeof value, &slots, &text, &length);
            if (name != NULL) {
                kest_wire_say(&said, first ? "{\"name\":" : ",{\"name\":");
                kest_wire_text(&said, name);
                kest_wire_say(&said, ",\"value\":");
                if (text == NULL) {
                    kest_wire_text(&said, value);
                } else {
                    quoted_text(&said, text, length);
                }
                kest_wire_say(&said, ",\"variablesReference\":0}");
                first = false;
            }
            slot = (uint16_t)(slot + (slots == 0 ? 1 : slots));
        }
    }
    kest_wire_say(&said, "]}");
    answer(adapter, request, !said.broke, NULL, said.bytes);
    kest_wire_let_go(&said);
}

// A request that moves the machine, answered before it moves: the editor is
// told the request was taken and then told where the machine ended up.
static void moving(Adapter *adapter, const KestJson *request, KestStep how,
                   bool stepping) {
    if (!adapter->debugging || !adapter->debugger.running) {
        answer(adapter, request, false, "nothing is running", NULL);
        return;
    }
    answer(adapter, request, true, NULL,
           stepping ? NULL : "{\"allThreadsContinued\":true}");
    KestDebugState state = stepping
                               ? kest_debugger_step(&adapter->debugger, how)
                               : kest_debugger_continue(&adapter->debugger);
    after(adapter, state, stepping ? "step" : "breakpoint");
}

static bool command_is(const KestJson *command, const char *name) {
    return command != NULL && command->kind == KEST_JSON_TEXT &&
           strcmp(command->text, name) == 0;
}

static void handle(Adapter *adapter, const KestJson *request) {
    const KestJson *command = kest_wire_member(request, "command");
    if (command_is(command, "initialize")) {
        answer(adapter, request, true, NULL,
               "{\"supportsConfigurationDoneRequest\":true,"
               "\"supportsTerminateRequest\":true}");
        event(adapter, "initialized", NULL);
    } else if (command_is(command, "launch")) {
        const KestJson *program =
            kest_wire_down(request, "arguments", "program");
        if (program == NULL || program->kind != KEST_JSON_TEXT) {
            answer(adapter, request, false,
                   "`launch` names the program to run as `program`", NULL);
            return;
        }
        FILE *diagnostics = kest_scratch_file();
        const char *why = launch(adapter, program->text, diagnostics);
        long nothing_read = 0;
        relay(adapter, diagnostics, &nothing_read, "stderr");
        if (diagnostics != NULL) {
            fclose(diagnostics);
        }
        answer(adapter, request, why == NULL, why, NULL);
    } else if (command_is(command, "setBreakpoints")) {
        breakpoints(adapter, request);
    } else if (command_is(command, "setExceptionBreakpoints")) {
        answer(adapter, request, true, NULL, "{\"breakpoints\":[]}");
    } else if (command_is(command, "configurationDone")) {
        answer(adapter, request, true, NULL, NULL);
        if (adapter->debugging && !adapter->debugger.running) {
            after(adapter,
                  kest_debugger_run(&adapter->debugger, adapter->entry),
                  "breakpoint");
        }
    } else if (command_is(command, "threads")) {
        answer(adapter, request, true, NULL,
               "{\"threads\":[{\"id\":1,\"name\":\"main\"}]}");
    } else if (command_is(command, "stackTrace")) {
        stack(adapter, request);
    } else if (command_is(command, "scopes")) {
        scopes(adapter, request);
    } else if (command_is(command, "variables")) {
        variables(adapter, request);
    } else if (command_is(command, "continue")) {
        moving(adapter, request, KEST_STEP_OVER, false);
    } else if (command_is(command, "next")) {
        moving(adapter, request, KEST_STEP_OVER, true);
    } else if (command_is(command, "stepIn")) {
        moving(adapter, request, KEST_STEP_INTO, true);
    } else if (command_is(command, "stepOut")) {
        moving(adapter, request, KEST_STEP_OUT, true);
    } else if (command_is(command, "disconnect") ||
               command_is(command, "terminate")) {
        clear_session(adapter);
        answer(adapter, request, true, NULL, NULL);
        adapter->over = true;
    } else {
        // Said rather than left unanswered: an editor waits for a reply to
        // every request, and one that never comes is a debugger that hangs.
        answer(adapter, request, false, "this adapter does not do that", NULL);
    }
}

int kest_dap_serve(const char *library, KestHostMaker make, FILE *in,
                   FILE *out) {
    Adapter adapter;
    memset(&adapter, 0, sizeof adapter);
    adapter.out = out;
    adapter.library = library;
    adapter.make = make;
    KestArena *arena = kest_arena_new();
    if (arena == NULL) {
        return 1;
    }
    while (!adapter.over) {
        char *body = NULL;
        size_t length = 0;
        KestWireNext next = kest_wire_next(in, &body, &length);
        if (next == KEST_WIRE_ENDED) {
            break;
        }
        if (next == KEST_WIRE_UNHELD) {
            unread(&adapter, KEST_STARVED_CODE
                   ": a message was not read: " KEST_STARVED_SAYS);
            continue;
        }
        KestMark before = kest_arena_mark(arena);
        KestJson *request = NULL;
        KestWireRead read = kest_wire_read(arena, body, length, &request);
        switch (read) {
        case KEST_WIRE_JSON:
            handle(&adapter, request);
            break;
        case KEST_WIRE_NO_ROOM:
            unread(&adapter, KEST_STARVED_CODE
                   ": a message was not read: " KEST_STARVED_SAYS);
            break;
        case KEST_WIRE_NOT_JSON:
            unread(&adapter, "a message that is not JSON was not read");
            break;
        case KEST_WIRE_TOO_DEEP: {
            char why[96];
            snprintf(why, sizeof why,
                     "a message nesting more than %d deep was not read",
                     KEST_WIRE_DEEPEST);
            unread(&adapter, why);
            break;
        }
        }
        kest_arena_rewind(arena, before);
        free(body);
    }
    clear_session(&adapter);
    kest_arena_free(arena);
    return 0;
}
