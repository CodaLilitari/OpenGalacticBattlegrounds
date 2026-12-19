/*
 * Live controller for swgb_host.c. Only the guest's existing poll callback
 * touches HLE state. Each input line gets one reply after its last step, so
 * pipe input never needs a reader thread or a second command queue.
 */
static FILE *agent_out;
static int agent_cc;

static int agent_open(void) {
    /* Reserve the original stdout for protocol replies. Ordinary guest and
     * runtime diagnostics, including printf, go to the diagnostic stream. */
#ifdef _WIN32
    int fd = _dup(1);
    if (fd < 0 || _dup2(2, 1) < 0 || _setmode(fd, _O_BINARY) < 0) return -1;
    agent_out = _fdopen(fd, "wb");
#else
    int fd = dup(STDOUT_FILENO);
    if (fd < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return -1;
    agent_out = fdopen(fd, "w");
#endif
    return agent_out ? 0 : -1;
}

/* Return immediately on an idle pipe. A closed controller owns the lifetime
 * of this headless process, including when it ends partway through a line. */
static int agent_read(char *buf, int capacity) {
#ifdef _WIN32
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD available, n;
    if (!PeekNamedPipe(in, NULL, 0, NULL, &available, NULL)) {
        if (GetLastError() == ERROR_BROKEN_PIPE) exit(0);
        fprintf(stderr, "[agent] expected a pipe on stdin\n");
        exit(2);
    }
    if (!available) return 0;
    if (available > (DWORD)capacity) available = (DWORD)capacity;
    if (!ReadFile(in, buf, available, &n, NULL) || !n) exit(0);
    return (int)n;
#else
    struct pollfd in = { STDIN_FILENO, POLLIN, 0 };
    int ready = poll(&in, 1, 0);
    if (!ready || (ready < 0 && errno == EINTR)) return 0;
    if (ready < 0) exit(2);
    ssize_t n = read(STDIN_FILENO, buf, (size_t)capacity);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) return 0;
    if (n <= 0) exit(n < 0 ? 2 : 0);
    return (int)n;
#endif
}

/* Read at most one chunk per poll. Drop a bad line in full, even if split
 * over many reads, so its suffix cannot be interpreted as a new command. */
static char *agent_line(void) {
    static char buf[512], line[256];
    static int next, end, len, bad;
    if (next == end) {
        next = 0;
        end = agent_read(buf, sizeof buf);
    }
    while (next < end) {
        unsigned char ch = (unsigned char)buf[next++];
        if (ch == '\n') {
            line[bad ? 0 : len] = 0;
            len = bad = 0;
            return line;
        }
        if (ch < 32 || ch > 126 || len == (int)sizeof line - 1) bad = 1;
        else line[len++] = (char)ch;
    }
    return NULL;
}

/* Errors are fixed strings, never caller-supplied text. */
static void agent_reply(const char *error) {
    if (error) {
        fprintf(agent_out, "{\"ok\":false,\"error\":\"%s\"}\n", error);
    } else {
        int x = 0, y = 0, w = 0, h = 0, bpp = 0;
        hle_input_position(&x, &y);
        hle_dd_mode(&w, &h, &bpp);
        fprintf(agent_out,
                "{\"ok\":true,\"edition\":\"%s\",\"frame\":%d,\"width\":%d,"
                "\"height\":%d,\"bpp\":%d,\"cursor_x\":%d,\"cursor_y\":%d,"
                "\"cursor_visible\":%s,\"focus\":%u}\n",
                agent_cc ? "cc" : "base", g_frame_count, w, h, bpp, x, y,
                hle_cursor_shown() ? "true" : "false", (unsigned)hle_focus_window());
    }
    if (fflush(agent_out) || ferror(agent_out)) exit(1);
}

/* Each field must be a complete decimal token in the specified range. */
static int agent_number(char **args, int lo, int hi, int *out) {
    char *p = *args, *end;
    while (*p == ' ') p++;
    if (!isdigit((unsigned char)*p) && !(*p == '-' && lo < 0)) return 0;
    errno = 0;
    long n = strtol(p, &end, 10);
    if (errno || end == p || (*end && *end != ' ') || n < lo || n > hi) return 0;
    *args = end;
    *out = (int)n;
    return 1;
}

static int agent_key(const char *name) {
    uint32_t vk, scan;
    if (!*name || strchr(name, ' ')) return 0;
    /* The script parser also accepts raw VK values and loose F-key suffixes.
     * The live interface only exposes names and single alphanumeric keys. */
    if (isdigit((unsigned char)name[0]) && name[1]) return 0;
    if (toupper((unsigned char)name[0]) == 'F' && name[1] &&
        (name[1] == '0' || strlen(name) > 3 || strspn(name + 1, "0123456789") != strlen(name + 1)))
        return 0;
    if (!parse_key(name, &vk, &scan)) return 0;
    push_key((int)vk, (int)scan);
    return 1;
}

/* Whitelist complete actions, never expose paths or the script parser. */
static const char *agent_command(char *line) {
    if (!strcmp(line, "state")) return NULL;
    if (!strcmp(line, "snap"))
        return snap_current("agent.ppm") ? "frame not available or write failed" : NULL;
    if (!strcmp(line, "quit")) {
        agent_reply(NULL);
        exit(0);
    }
    char *args = strchr(line, ' ');
    if (!args) return "invalid command";
    *args++ = 0;
    int n;
    if (!strcmp(line, "type")) {
        if (!*args || strlen(args) > 100) return "expected 1 to 100 characters";
        for (; *args; args++)
            if (!push_ascii_char(*args)) return "unsupported character";
    } else if (!strcmp(line, "key")) {
        if (!agent_key(args)) return "unknown key";
    } else if (!strcmp(line, "wait_ms")) {
        if (!agent_number(&args, 1, 10000, &n) || *args) return "invalid milliseconds";
        push_step(OP_WAIT_MS, n, 0, NULL);
    } else if (!strcmp(line, "wait_frames")) {
        if (!agent_number(&args, 1, 300, &n) || *args) return "invalid frame count";
        push_step(OP_WAIT_FRAMES, n, 1, NULL);
    } else if (!strcmp(line, "wheel")) {
        if (!agent_number(&args, -1200, 1200, &n) || *args || !n) return "invalid wheel delta";
        push_step(OP_WHEEL, n, 0, NULL);
    } else {
        int w = 0, h = 0, bpp = 0, x, y, x2, y2;
        hle_dd_mode(&w, &h, &bpp);
        if (!agent_number(&args, 0, w - 1, &x) || !agent_number(&args, 0, h - 1, &y))
            return "expected coordinates within the current display";
        if (!strcmp(line, "drag")) {
            if (!agent_number(&args, 0, w - 1, &x2) || !agent_number(&args, 0, h - 1, &y2) ||
                !agent_number(&args, 1, 60, &n) || *args) return "invalid drag";
            push_drag(x, y, x2, y2, n);
        } else if (*args) return "unexpected arguments";
        else if (!strcmp(line, "move")) push_step(OP_MOVE, x, y, NULL);
        else if (!strcmp(line, "lclick") || !strcmp(line, "rclick") || !strcmp(line, "dblclick"))
            push_click(x, y, !strcmp(line, "rclick"), !strcmp(line, "dblclick"));
        else return "unknown command";
    }
    return NULL;
}

static void agent_on_poll(void) {
    if (!g_nsteps) {
        char *line = agent_line();
        if (!line) return;
        g_step_idx = g_step_started = 0;
        const char *error = agent_command(line);
        if (error || !g_nsteps) {
            g_nsteps = 0;  /* Discard any prefix of a rejected type command. */
            agent_reply(error);
            return;
        }
    }
    on_poll();
    if (g_step_idx == g_nsteps) {
        g_nsteps = 0;
        agent_reply(NULL);
    } else if (g_steps[g_step_idx].op == OP_WAIT_FRAMES && g_step_started &&
               (uint32_t)(hle_ticks_ms() - g_step_t0) >= 20000u) {
        g_nsteps = 0;
        agent_reply("frame wait timed out");
    }
}
