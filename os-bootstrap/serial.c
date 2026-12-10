// a device's serial shell in a console: the port and this terminal
// raw, bytes copied both ways until either side closes
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

static int raw(int fd, struct termios* was) {
    struct termios t;
    if (tcgetattr(fd, &t)) return -1;
    if (was) *was = t;
    cfmakeraw(&t);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    return tcsetattr(fd, TCSANOW, &t);
}

// all of n bytes out, or -1
static int put(int fd, const char* b, ssize_t n) {
    while (n > 0) {
        ssize_t w = write(fd, b, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        b += w;
        n -= w;
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s /dev/ttyACMn\n", argv[0]);
        return 2;
    }
    int port = open(argv[1], O_RDWR | O_NOCTTY);
    if (port < 0) {
        perror(argv[1]);
        return 1;
    }
    raw(port, NULL);
    struct termios was;
    int term = isatty(0) && raw(0, &was) == 0;
    // a newline: the device's shell prints its prompt again
    put(port, "\n", 1);
    struct pollfd p[2] = { { 0, POLLIN, 0 }, { port, POLLIN, 0 } };
    char b[4096];
    for (;;) {
        if (poll(p, 2, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (p[0].revents & (POLLIN | POLLHUP)) {
            ssize_t n = read(0, b, sizeof b);
            if (n <= 0 || put(port, b, n)) break;
        }
        if (p[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(port, b, sizeof b);
            // unplugged: the port reads nothing more
            if (n <= 0 || put(1, b, n)) break;
        }
    }
    if (term) tcsetattr(0, TCSANOW, &was);
    fprintf(stderr, "\r\n%s closed\r\n", argv[1]);
    return 0;
}
