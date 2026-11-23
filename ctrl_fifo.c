// External control socket for scripted/headless use. When the environment variable
// BLASTEM_CTRL_SOCK is set to a path, blastem binds a Unix-domain stream socket there and
// polls it once per frame for newline-terminated commands, so an external process can drive
// the emulated gamepad and trigger screenshots without window focus or synthetic key events:
//
//   pad <num> down <button>   press a pad button (num matches the gamepad
//   pad <num> up <button>     number in the io config, normally 1 or 2)
//   screenshot <path>         save the next rendered frame (.png or .ppm)
//   script <path>             load a frame-scripted input file: "<frame> down|up|shot|burst|log"
//                             lines applied at exact video frames, so a driving sequence and
//                             its screenshots replay identically run to run (see kit_script.h)
//   frame                     print "KIT FRAME frame=<N>" for the frame being rendered
//   logframes on|off          tag KDEBUG MESSAGE lines with the frame they came from
//   burst <count> <prefix>    save <count> CONSECUTIVE frames to <prefix>00000.png, ...
//                             ("burst 0" cancels). Every frame is captured, unlike a loop of
//                             screenshot commands, which only samples what the socket
//                             round-trip happens to land on.
//   vramdump <path>           dump a binary VRAM/CRAM/VSRAM/regs snapshot at the next frame
//                             boundary (KITVDMP1 format; see kit_prof.c for the file layout)
//
// Buttons: up down left right a b c x y z start mode
//
// Unix-domain sockets (AF_UNIX) work identically on Linux, macOS, and Windows 10+, so this is
// one transport for all three. Input is injected through the same gamepad_down/up entry points
// the SDL keyboard/joystick bindings use.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctrl_fifo.h"
#include "ctrl_v2.h"
#include <ctype.h>
#include "net.h"
#include "blastem.h"
#include "system.h"
#include "io.h"
#include "render.h"
#include "util.h"
#include "genesis.h"
#include "kit_prof.h"
#include "kit_script.h"

#ifdef _WIN32
#include <winsock2.h>
#include <afunix.h>
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/un.h>
#include <unistd.h>
#endif

static int listen_fd = -1;
static int client_fd = -1;

// Point the profiler at the running Genesis 68K, once. Safe to call before every prof/vramhash
// command; kit_prof_set_context only latches the first non-null context it is given.
static void kit_prof_bind_system(void)
{
	if (current_system && current_system->type == SYSTEM_GENESIS) {
		genesis_context *gen = (genesis_context *)current_system;
		kit_prof_set_context(gen->m68k);
	}
}

static void process_command(char *line)
{
	char *cmd = strtok(line, " \t");
	if (!cmd) {
		return;
	}
	if (!strcmp(cmd, "pad")) {
		char *num = strtok(NULL, " \t");
		char *action = strtok(NULL, " \t");
		char *button_name = strtok(NULL, " \t");
		if (!num || !action || !button_name) {
			warning("ctrl_sock: expected 'pad <num> <down|up> <button>'\n");
			return;
		}
		uint8_t button = kit_parse_button(button_name);
		if (button == BUTTON_INVALID) {
			warning("ctrl_sock: unknown button '%s'\n", button_name);
			return;
		}
		if (!current_system) {
			return;
		}
		if (!strcmp(action, "down")) {
			if (current_system->gamepad_down) {
				current_system->gamepad_down(current_system, atoi(num), button);
			}
		} else if (!strcmp(action, "up")) {
			if (current_system->gamepad_up) {
				current_system->gamepad_up(current_system, atoi(num), button);
			}
		} else {
			warning("ctrl_sock: unknown pad action '%s'\n", action);
		}
	} else if (!strcmp(cmd, "screenshot")) {
		char *path = strtok(NULL, "");
		while (path && (*path == ' ' || *path == '\t')) {
			path++;
		}
		if (path && *path) {
			render_save_screenshot(strdup(path));
		} else {
			warning("ctrl_sock: expected 'screenshot <path>'\n");
		}
	} else if (!strcmp(cmd, "burst")) {
		char *count_str = strtok(NULL, " \t");
		char *prefix = strtok(NULL, "");
		while (prefix && (*prefix == ' ' || *prefix == '\t')) {
			prefix++;
		}
		long count = count_str ? strtol(count_str, NULL, 10) : 0;
		if (count > 0 && prefix && *prefix) {
			render_save_screenshot_burst(strdup(prefix), (uint32_t)count);
		} else if (count_str && !count) {
			render_save_screenshot_burst(NULL, 0);
		} else {
			warning("ctrl_sock: expected 'burst <count> <prefix>' or 'burst 0'\n");
		}
	} else if (!strcmp(cmd, "script")) {
		char *path = strtok(NULL, "");
		while (path && (*path == ' ' || *path == '\t')) {
			path++;
		}
		kit_script_set_capture(render_save_screenshot, render_save_screenshot_burst);
		kit_script_load(path);
	} else if (!strcmp(cmd, "frame")) {
		kit_script_report_frame();
	} else if (!strcmp(cmd, "logframes")) {
		char *state = strtok(NULL, " \t");
		if (state && !strcmp(state, "on")) {
			kit_script_set_logframes(1);
		} else if (state && !strcmp(state, "off")) {
			kit_script_set_logframes(0);
		} else {
			warning("ctrl_sock: expected 'logframes <on|off>'\n");
		}
	} else if (!strcmp(cmd, "prof")) {
		char *sub = strtok(NULL, " \t");
		if (!sub) {
			warning("ctrl_sock: expected 'prof <bracket|lap|clear|log> ...'\n");
			return;
		}
		kit_prof_bind_system();
		if (!strcmp(sub, "lap")) {
			char *name = strtok(NULL, " \t");
			char *addr = strtok(NULL, " \t");
			if (!name || !addr) {
				warning("ctrl_sock: expected 'prof lap <name> <addr_hex>'\n");
				return;
			}
			kit_prof_add_lap(name, (uint32_t)strtoul(addr, NULL, 16));
		} else if (!strcmp(sub, "bracket")) {
			char *name = strtok(NULL, " \t");
			char *start = strtok(NULL, " \t");
			char *end = strtok(NULL, " \t");
			if (!name || !start || !end) {
				warning("ctrl_sock: expected 'prof bracket <name> <start_hex> <end_hex>'\n");
				return;
			}
			uint32_t start_addr = (uint32_t)strtoul(start, NULL, 16);
			uint32_t end_addr = (uint32_t)strtoul(end, NULL, 16);
			kit_prof_add_bracket(name, start_addr, end_addr);
		} else if (!strcmp(sub, "clear")) {
			kit_prof_clear();
		} else if (!strcmp(sub, "log")) {
			char *state = strtok(NULL, " \t");
			if (state && !strcmp(state, "on")) {
				kit_prof_set_log(1);
			} else if (state && !strcmp(state, "off")) {
				kit_prof_set_log(0);
			} else {
				warning("ctrl_sock: expected 'prof log <on|off>'\n");
			}
		} else {
			warning("ctrl_sock: unknown prof subcommand '%s'\n", sub);
		}
	} else if (!strcmp(cmd, "vramdump")) {
		char *path = strtok(NULL, "");
		while (path && (*path == ' ' || *path == '\t')) {
			path++;
		}
		if (path && *path) {
			kit_prof_bind_system();
			kit_prof_request_vramdump(path);
		} else {
			warning("ctrl_sock: expected 'vramdump <path>'\n");
		}
	} else if (!strcmp(cmd, "vramhash")) {
		char *state = strtok(NULL, " \t");
		kit_prof_bind_system();
		if (state && !strcmp(state, "on")) {
			kit_prof_set_vramhash(1);
		} else if (state && !strcmp(state, "off")) {
			kit_prof_set_vramhash(0);
		} else {
			warning("ctrl_sock: expected 'vramhash <on|off>'\n");
		}
	} else if (!strcmp(cmd, "hud")) {
		char *sub = strtok(NULL, " \t");
		kit_prof_bind_system();
		if (!sub) {
			warning("ctrl_sock: expected 'hud <on|off|gamefps|idle|fpsgap> ...'\n");
			return;
		}
		if (!strcmp(sub, "on")) {
			kit_hud_on();
		} else if (!strcmp(sub, "off")) {
			kit_hud_off();
		} else if (!strcmp(sub, "gamefps")) {
			char *addr = strtok(NULL, " \t");
			if (!addr) {
				warning("ctrl_sock: expected 'hud gamefps <addr_hex>'\n");
				return;
			}
			kit_hud_set_gamefps((uint32_t)strtoul(addr, NULL, 16));
		} else if (!strcmp(sub, "idle")) {
			char *arg = strtok(NULL, " \t");
			if (!arg) {
				warning("ctrl_sock: expected 'hud idle <addr_hex|auto>'\n");
				return;
			}
			if (!strcmp(arg, "auto")) {
				kit_hud_set_idle_auto();
			} else {
				kit_hud_set_idle_manual((uint32_t)strtoul(arg, NULL, 16));
			}
		} else if (!strcmp(sub, "fpsgap")) {
			char *cyc = strtok(NULL, " \t");
			if (!cyc) {
				warning("ctrl_sock: expected 'hud fpsgap <cycles>'\n");
				return;
			}
			kit_hud_set_fpsgap((uint32_t)strtoul(cyc, NULL, 10));
		} else {
			warning("ctrl_sock: unknown hud subcommand '%s'\n", sub);
		}
	} else if (!strcmp(cmd, "watchlog")) {
#ifdef NEW_CORE
		char *sub = strtok(NULL, " \t");
		kit_prof_bind_system();
		if (sub && !strcmp(sub, "add")) {
			char *addr = strtok(NULL, " \t");
			if (!addr) {
				warning("ctrl_sock: expected 'watchlog add <addr_hex>'\n");
				return;
			}
			kit_watch_add((uint32_t)strtoul(addr, NULL, 16));
		} else if (sub && !strcmp(sub, "clear")) {
			kit_watch_clear();
		} else {
			warning("ctrl_sock: expected 'watchlog <add <addr_hex>|clear>'\n");
		}
#else
		warning("watchlog: unsupported on the JIT core build\n");
#endif
	} else {
		warning("ctrl_sock: unknown command '%s'\n", cmd);
	}
}

static void ctrl_sock_init(void)
{
	const char *path = getenv("BLASTEM_CTRL_SOCK");
	if (!path || !*path) {
		return;
	}
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(addr.sun_path)) {
		warning("ctrl_sock: path too long (max %d): %s\n", (int)sizeof(addr.sun_path) - 1, path);
		return;
	}
	strcpy(addr.sun_path, path);

	socket_init();
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) {
		warning("ctrl_sock: socket() failed (err %d)\n", socket_last_error());
		return;
	}
	remove(path); // clear any stale socket file from a previous run
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		warning("ctrl_sock: failed to bind %s (err %d)\n", path, socket_last_error());
		socket_close(fd);
		return;
	}
	if (listen(fd, 1) < 0) {
		warning("ctrl_sock: failed to listen on %s (err %d)\n", path, socket_last_error());
		socket_close(fd);
		return;
	}
	socket_blocking(fd, 0);
	listen_fd = fd;
	debug_message("ctrl_sock: listening on %s\n", path);
}

static char input[65537];
static size_t buffered;
static char *response;
static size_t sent;
static int mode; /* 0 undecided, 1 legacy, 2 JSONL */

static void close_client(void)
{
    socket_close(client_fd);
    client_fd = -1;
    buffered = 0;
    free(response);
    response = NULL;
    sent = 0;
    mode = 0;
    ctrl_v2_reset();
}

void ctrl_fifo_poll(void)
{
    static uint8_t initialized;
    if (!initialized) {
        initialized = 1;
        ctrl_sock_init();
    }
    if (listen_fd < 0) return;
    if (client_fd < 0) {
        int c = accept(listen_fd, NULL, NULL);
        if (c < 0) return;
        socket_blocking(c, 0);
        client_fd = c;
    }
    /* Bounded work per event poll; partial writes never block emulation. */
    for (int work = 0; work < 8; work++) {
        if (!response && mode == 2) response = ctrl_v2_take_response();
        if (response) {
#ifdef MSG_NOSIGNAL
            int flags = MSG_NOSIGNAL;
#else
            int flags = 0;
#endif
            int n = send(client_fd, response + sent, strlen(response) - sent, flags);
            if (n < 0 && socket_error_is_wouldblock()) return;
            if (n <= 0) { close_client(); return; }
            sent += n;
            if (response[sent]) return;
            free(response);
            response = NULL;
            sent = 0;
            if (ctrl_v2_disconnect) { close_client(); return; }
        }
        char *newline = memchr(input, '\n', buffered);
        if (newline) {
            size_t length = newline - input;
            input[length] = 0;
            if (!mode) {
                size_t first = 0;
                while (first < length && isspace((unsigned char)input[first])) first++;
                if (first < length) mode = input[first] == '{' ? 2 : 1;
            }
            if (mode == 2) response = ctrl_v2_command(input, length);
            else if (mode == 1) process_command(input);
            buffered -= length + 1;
            memmove(input, newline + 1, buffered);
            continue;
        }
        if (buffered == sizeof(input) - 1) { close_client(); return; }
        int n = recv(client_fd, input + buffered, sizeof(input) - 1 - buffered, 0);
        if (n > 0) buffered += n;
        else if (n < 0 && socket_error_is_wouldblock()) return;
        else { close_client(); return; }
    }
}

void ctrl_fifo_wait(uint32_t ms)
{
    int fd = client_fd >= 0 ? client_fd : listen_fd;
    if (fd < 0) {
        render_sleep_ms(ms);
        return;
    }
    fd_set readable, writable;
    FD_ZERO(&readable);
    FD_ZERO(&writable);
    FD_SET(fd, &readable);
    if (response) FD_SET(fd, &writable);
    struct timeval delay = {ms / 1000, (ms % 1000) * 1000};
    select(fd + 1, &readable, response ? &writable : NULL, NULL, &delay);
}
