/*
 * bridge - tiny HTTP server that streams both controllers to the 3D UI.
 *
 * SIMULATION ONLY. Runs as an ordinary, low-priority process: if it
 * crashes or stalls, interlockd does not care, because the bridge is only
 * ever a client of the safety kernel.
 *
 *   GET /events            Server-Sent Events, one JSON frame every 33 ms
 *   GET /cmd?c=mode%20x    send one operator command to BOTH machines
 *   GET /fault?k=<kind>    fault injection: kill-dosimetry, kill-turntable,
 *                          hang-dosimetry, recover
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/socket.h>

#include "linac.h"

static const char *bindir = "/data/home/root/linac";

static const char *state_name(int s)
{
    static const char *n[] = { "IDLE", "SETUP", "READY", "BEAM", "COMPLETE",
                               "REFUSED", "FAULT", "MALFUNCTION" };
    return s >= 0 && s < (int)(sizeof n / sizeof n[0]) ? n[s] : "?";
}

struct link { const char *name; int coid; };

static int query(struct link *l, int type, const char *text, void *out, size_t n)
{
    if (l->coid == -1)
        l->coid = name_open(l->name, 0);
    if (l->coid == -1)
        return -1;
    int rc;
    if (type == MSG_STATUS) {
        msg_status_t q = { .type = MSG_STATUS };
        rc = MsgSend(l->coid, &q, sizeof q, out, n);
    } else {
        msg_command_t c = { .type = MSG_COMMAND };
        strlcpy(c.text, text, sizeof c.text);
        rc = MsgSend(l->coid, &c, sizeof c, out, n);
    }
    if (rc == -1) {
        name_close(l->coid);
        l->coid = -1;
    }
    return rc;
}

static int json_str(char *o, size_t n, const char *s)
{
    size_t k = 0;
    if (k < n) o[k++] = '"';
    for (; *s && k + 3 < n; s++) {
        if (*s == '"' || *s == '\\') o[k++] = '\\';
        if ((unsigned char)*s < 0x20) continue;
        o[k++] = *s;
    }
    if (k < n) o[k++] = '"';
    o[k < n ? k : n - 1] = 0;
    return (int)k;
}

static int json_machine(char *o, size_t n, const char *key, struct link *l)
{
    linac_status_t s;
    if (query(l, MSG_STATUS, NULL, &s, sizeof s) == -1)
        return snprintf(o, n, "\"%s\":null", key);

    int k = snprintf(o, n,
        "\"%s\":{\"state\":\"%s\",\"mode\":%d,\"current\":%d,\"tt\":%d,\"ttMoving\":%d,"
        "\"target\":%d,\"dose\":%.1f,\"beam\":%d,\"gen\":%u,\"ttAlive\":%d,\"dosiAlive\":%d,"
        "\"ttAck\":%d,\"dosiAck\":%d,\"faults\":%d,\"deadlineMet\":%d,\"seq\":%u,\"message\":",
        key, state_name(s.state), s.mode, s.beam_current, s.tt_pos, s.tt_moving,
        s.target_cgy, s.delivered_x10 / 10.0, s.beam_on, s.gen, s.tt_alive, s.dosi_alive,
        s.tt_acked, s.dosi_acked, s.faults, s.deadline_met, s.seq);
    k += json_str(o + k, n - k, s.message);
    k += snprintf(o + k, n - k, ",\"log\":[");
    int first = 1;
    for (int i = 0; i < LOG_LINES; i++) {
        if (!s.log[i][0]) continue;
        if (!first) o[k++] = ',';
        first = 0;
        k += json_str(o + k, n - k, s.log[i]);
    }
    k += snprintf(o + k, n - k, "]}");
    return k;
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++, o++) {
        if (*s == '+') *o = ' ';
        else if (*s == '%' && s[1] && s[2]) {
            char h[3] = { s[1], s[2], 0 };
            *o = (char)strtol(h, NULL, 16);
            s += 2;
        } else *o = *s;
    }
    *o = 0;
}

static const char *HDR =
    "HTTP/1.1 200 OK\r\n"
    "Access-Control-Allow-Origin: *\r\n"
    "Cache-Control: no-cache\r\n";

static void send_all(int fd, const char *b, size_t n)
{
    while (n) {
        ssize_t w = send(fd, b, n, 0);
        if (w <= 0) return;
        b += w; n -= w;
    }
}

static void reply_json(int fd, const char *body)
{
    char h[256];
    int n = snprintf(h, sizeof h, "%sContent-Type: application/json\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n\r\n", HDR, strlen(body));
    send_all(fd, h, n);
    send_all(fd, body, strlen(body));
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void stream_events(int fd)
{
    struct link a = { LINAC_NAME, -1 }, b = { LEGACY_NAME, -1 };
    char h[256];
    int n = snprintf(h, sizeof h, "%sContent-Type: text/event-stream\r\n"
                     "Connection: keep-alive\r\n\r\n", HDR);
    send_all(fd, h, n);
    static char buf[8192];
    char *out = malloc(sizeof buf);
    struct timespec period = { 0, 33 * 1000000 };
    for (;;) {
        int k = snprintf(out, sizeof buf, "data: {\"t\":%llu,", (unsigned long long)now_ms());
        k += json_machine(out + k, sizeof buf - k, "sentinel", &a);
        out[k++] = ',';
        k += json_machine(out + k, sizeof buf - k, "legacy", &b);
        k += snprintf(out + k, sizeof buf - k, "}\n\n");
        if (send(fd, out, k, MSG_NOSIGNAL) <= 0)
            break;
        nanosleep(&period, NULL);
    }
    free(out);
    if (a.coid != -1) name_close(a.coid);
    if (b.coid != -1) name_close(b.coid);
}

static void run(const char *cmd)
{
    fprintf(stderr, "bridge: %s\n", cmd);
    system(cmd);
}

static void handle_fault(int fd, const char *k)
{
    char cmd[256];
    if (!strcmp(k, "kill-dosimetry"))       run("slay -f -Q dosimetry");
    else if (!strcmp(k, "kill-turntable"))  run("slay -f -Q turntable");
    else if (!strcmp(k, "hang-dosimetry"))  run("slay -f -Q -s SIGSTOP dosimetry");
    else if (!strcmp(k, "recover")) {
        /* Restart both subsystems from a clean state, hung or dead. */
        run("slay -f -Q -s SIGKILL dosimetry; slay -f -Q -s SIGKILL turntable");
        snprintf(cmd, sizeof cmd, "on -p 30 %s/turntable >/tmp/turntable.log 2>&1 &", bindir);
        run(cmd);
        snprintf(cmd, sizeof cmd, "on -p 30 %s/dosimetry >/tmp/dosimetry.log 2>&1 &", bindir);
        run(cmd);
    } else {
        reply_json(fd, "{\"ok\":false,\"error\":\"unknown fault\"}");
        return;
    }
    reply_json(fd, "{\"ok\":true}");
}

static void *client(void *arg)
{
    int fd = (int)(intptr_t)arg;
    char req[1024];
    ssize_t n = recv(fd, req, sizeof req - 1, 0);
    if (n <= 0) { close(fd); return NULL; }
    req[n] = 0;

    char path[512] = "";
    sscanf(req, "GET %511s", path);

    if (!strcmp(path, "/events")) {
        stream_events(fd);
    } else if (!strncmp(path, "/cmd?c=", 7)) {
        url_decode(path + 7);
        struct link a = { LINAC_NAME, -1 }, b = { LEGACY_NAME, -1 };
        char ra[96] = "unreachable", rb[96] = "unreachable", body[512], *p;
        query(&a, MSG_COMMAND, path + 7, ra, sizeof ra);
        query(&b, MSG_COMMAND, path + 7, rb, sizeof rb);
        p = body + sprintf(body, "{\"sentinel\":");
        p += json_str(p, 120, ra);
        p += sprintf(p, ",\"legacy\":");
        p += json_str(p, 120, rb);
        strcpy(p, "}");
        reply_json(fd, body);
        if (a.coid != -1) name_close(a.coid);
        if (b.coid != -1) name_close(b.coid);
    } else if (!strncmp(path, "/fault?k=", 9)) {
        handle_fault(fd, path + 9);
    } else {
        reply_json(fd, "{\"service\":\"linac-sentinel bridge\",\"endpoints\":[\"/events\",\"/cmd?c=\",\"/fault?k=\"]}");
    }
    close(fd);
    return NULL;
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? atoi(argv[1]) : 8080;
    if (argc > 2) bindir = argv[2];
    signal(SIGPIPE, SIG_IGN);

    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port),
                             .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(s, (struct sockaddr *)&a, sizeof a) == -1 || listen(s, 16) == -1) {
        perror("bridge: bind/listen");
        return 1;
    }
    fprintf(stderr, "bridge: http://0.0.0.0:%d\n", port);
    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c == -1) continue;
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_create(&t, &at, client, (void *)(intptr_t)c);
        pthread_attr_destroy(&at);
    }
}
