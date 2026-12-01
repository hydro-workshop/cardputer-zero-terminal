#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vterm.h>

enum { MAX_COLS = 64, MAX_ROWS = 16, HISTORY = 96 };
static int master = -1;
static pid_t shell_pid = -1;
static volatile sig_atomic_t closing;

static void stop(int signal)
{
    closing = 1;
}

static void close_session(void)
{
    if (shell_pid > 0)
        kill(shell_pid, SIGHUP);
    if (master >= 0)
        close(master);
    if (shell_pid <= 0)
        return;
    // Give the interactive shell a chance to hang up jobs in other process groups.
    const struct timespec pause = {.tv_nsec = 10000000};
    for (int i = 0; i < 15; ++i) {
        if (waitpid(shell_pid, NULL, WNOHANG) != 0)
            return;
        nanosleep(&pause, NULL);
    }
    kill(shell_pid, SIGKILL);
    waitpid(shell_pid, NULL, 0);
}

static VTerm *term;
static VTermScreen *screen;
static int cols, rows, history_count, history_next, offset;
static bool cursor_visible = true;
static char history[HISTORY][MAX_COLS];

static char glyph(const VTermScreenCell *cell)
{
    unsigned ch = cell->chars[0];
    if (!ch || ch == (unsigned)-1)
        return ' ';
    return ch >= 32 && ch <= 126 ? (char)ch : '?';
}

static int pushline(int width, const VTermScreenCell *cells, void *unused)
{
    char *line = history[history_next];
    memset(line, ' ', MAX_COLS);
    for (int i = 0; i < width && i < MAX_COLS; ++i)
        line[i] = glyph(&cells[i]);
    history_next = (history_next + 1) % HISTORY;
    if (history_count < HISTORY)
        ++history_count;
    if (offset > 0 && offset < history_count)
        ++offset;
    return 1;
}

static int property(VTermProp prop, VTermValue *value, void *unused)
{
    if (prop == VTERM_PROP_CURSORVISIBLE)
        cursor_visible = value->boolean;
    return 1;
}

static void reply(const char *text, size_t len, void *unused)
{
    if (master >= 0) {
        ssize_t written = write(master, text, len);
        (void)written;
    }
}

static bool frame(void)
{
    char packet[64 + (MAX_COLS + 1) * MAX_ROWS];
    VTermPos cursor;
    vterm_state_get_cursorpos(vterm_obtain_state(term), &cursor);
    int row = cursor_visible && !offset ? cursor.row : -1;
    int col = row >= 0 ? cursor.col : -1;
    int len = snprintf(packet, 64, "T %d %d %d\n", row, col, offset);
    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
            VTermScreenCell cell = {0};
            if (y < offset) {
                int at = (history_next + HISTORY - offset + y) % HISTORY;
                packet[len++] = history[at][x];
            } else {
                vterm_screen_get_cell(screen, (VTermPos){y - offset, x}, &cell);
                packet[len++] = glyph(&cell);
            }
        }
        packet[len++] = '\n';
    }
    return send(1, packet, len, MSG_NOSIGNAL | MSG_DONTWAIT) == len;
}

static bool launch(const char *shell)
{
    struct winsize dimensions = {.ws_row = rows, .ws_col = cols};
    pid_t parent = getpid();
    pid_t child = forkpty(&master, NULL, NULL, &dimensions);
    if (child < 0)
        return false;
    if (child == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0 || getppid() != parent)
            _exit(126);
        const char *name = strrchr(shell, '/');
        if (!name || setenv("TERM", "xterm", 1) < 0)
            _exit(126);
        unsetenv("LINES");
        unsetenv("COLUMNS");
        unsetenv("TERMCAP");
        const char *home = getenv("HOME");
        if (home && chdir(home) < 0)
            _exit(126);
        execl(shell, name + 1, "-i", (char *)NULL);
        _exit(127);
    }
    shell_pid = child;
    return fcntl(master, F_SETFL, O_NONBLOCK) == 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("cardputer-zero-terminal " APP_VERSION);
        return 0;
    }
    if (getuid() == 0 || getuid() != geteuid())
        return 1;
    struct passwd *account = getpwuid(getuid());
    if (!account || !account->pw_shell || account->pw_shell[0] != '/')
        return 1;
    struct sigaction handle = {.sa_handler = stop};
    sigemptyset(&handle.sa_mask);
    if (sigaction(SIGTERM, &handle, NULL) < 0 || sigaction(SIGHUP, &handle, NULL) < 0)
        return 1;
    const char hello[] = "CZAPP 1 terminal " APP_VERSION;
    if (send(1, hello, sizeof(hello) - 1, MSG_NOSIGNAL) < 0)
        return 1;
    static const VTermScreenCallbacks callbacks = {
        .sb_pushline = pushline, .settermprop = property,
    };
    bool dirty = false;
    char keys[257], output[4096];
    char input[4096];
    size_t queued = 0;
    while (!closing) {
        struct pollfd channels[] = {{0, POLLIN, 0}, {master, POLLIN | (queued ? POLLOUT : 0), 0}};
        int ready = poll(channels, 2, dirty ? 30 : -1);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0 || channels[0].revents & (POLLHUP | POLLERR | POLLNVAL))
            break;
        if (channels[0].revents & POLLIN) {
            ssize_t received = recv(0, keys, sizeof(keys) - 1, MSG_TRUNC);
            if (received <= 0 || received > 256)
                break;
            keys[received] = '\0';
            if (keys[0] == 'V') {
                int width, height;
                char extra;
                if (sscanf(keys, "V %d %d %c", &width, &height, &extra) != 2 ||
                    width < 1 || width > MAX_COLS || height < 1 || height > MAX_ROWS)
                    break;
                cols = width;
                rows = height;
                if (!term) {
                    term = vterm_new(rows, cols);
                    if (!term)
                        break;
                    vterm_set_utf8(term, 1);
                    vterm_output_set_callback(term, reply, NULL);
                    screen = vterm_obtain_screen(term);
                    vterm_screen_set_callbacks(screen, &callbacks, NULL);
                    vterm_screen_enable_altscreen(screen, 1);
                    vterm_screen_reset(screen, 1);
                    if (!launch(account->pw_shell))
                        break;
                } else {
                    struct winsize dimensions = {.ws_row = rows, .ws_col = cols};
                    vterm_set_size(term, rows, cols);
                    if (ioctl(master, TIOCSWINSZ, &dimensions) < 0)
                        break;
                }
                dirty = true;
            } else if (keys[0] == 'I' && master >= 0 && received > 1) {
                size_t len = (size_t)received - 1;
                if (len > sizeof(input) - queued)
                    break;
                memcpy(input + queued, keys + 1, len);
                queued += len;
                offset = 0;
                dirty = true;
            } else if (keys[0] == 'S' && received == 2 && (keys[1] == '+' || keys[1] == '-')) {
                int next = offset + (keys[1] == '+' ? rows : -rows);
                offset = next < 0 ? 0 : next > history_count ? history_count : next;
                dirty = true;
            } else {
                break;
            }
        }
        if (channels[1].revents & POLLOUT && queued) {
            ssize_t written = write(master, input, queued);
            if (written > 0) {
                queued -= written;
                memmove(input, input + written, queued);
            } else if (written < 0 && errno != EAGAIN && errno != EINTR) {
                break;
            }
        }
        if (channels[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t count = read(master, output, sizeof(output));
            if (count == 0 || (count < 0 && errno != EAGAIN && errno != EINTR)) {
                send(1, "X", 1, MSG_NOSIGNAL | MSG_DONTWAIT);
                break;
            }
            if (count > 0) {
                vterm_input_write(term, output, count);
                vterm_screen_flush_damage(screen);
                dirty = true;
            }
        }
        if (dirty && screen && frame())
            dirty = false;
    }
    close_session();
    if (term)
        vterm_free(term);
    return 0;
}
