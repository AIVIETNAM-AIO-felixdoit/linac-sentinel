/*
 * linacfs - resource manager that exposes the machine as /dev/linac.
 *
 * SIMULATION ONLY.
 *
 *   cat /dev/linac              live status of the interlocked machine
 *   echo "mode x" > /dev/linac  operator command, forwarded to interlockd
 *
 * Any POSIX tool or shell script on the target becomes an operator
 * console, while the safety logic stays in its own process behind a
 * message-passing boundary.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "linac.h"

static resmgr_connect_funcs_t cfuncs;
static resmgr_io_funcs_t      iofuncs;
static iofunc_attr_t          attr;
static int                    coid = -1;
static char                   snap[2048];
static size_t                 snap_len;

static const char *state_name(int s)
{
    static const char *n[] = { "IDLE", "SETUP", "READY", "BEAM ON", "COMPLETE",
                               "REFUSED", "FAULT", "MALFUNCTION" };
    return s >= 0 && s < (int)(sizeof n / sizeof n[0]) ? n[s] : "?";
}

static int link_up(void)
{
    if (coid == -1)
        coid = name_open(LINAC_NAME, 0);
    return coid != -1;
}

static int send_cmd(const char *text, char *reply, size_t n)
{
    msg_command_t c = { .type = MSG_COMMAND };
    strlcpy(c.text, text, sizeof c.text);
    if (!link_up() || MsgSend(coid, &c, sizeof c, reply, n) == -1) {
        if (coid != -1) { name_close(coid); coid = -1; }
        return -1;
    }
    return 0;
}

static void build_snapshot(void)
{
    linac_status_t s;
    msg_status_t q = { .type = MSG_STATUS };
    if (!link_up() || MsgSend(coid, &q, sizeof q, &s, sizeof s) == -1) {
        if (coid != -1) { name_close(coid); coid = -1; }
        snap_len = snprintf(snap, sizeof snap, "interlockd unreachable\n");
        return;
    }
    int n = snprintf(snap, sizeof snap,
        "LINAC Sentinel (simulation only)\n"
        "state      %s\n"
        "mode       %s   accelerator current %s\n"
        "turntable  %s%s   %s\n"
        "dosimetry  %s\n"
        "dose       %d.%d / %d cGy   beam %s\n"
        "prescription gen %u   trips %d   last trip within deadline: %s\n"
        "--\n",
        state_name(s.state), mode_name(s.mode), mode_name(s.beam_current),
        pos_name(s.tt_pos), s.tt_moving ? " (moving)" : "",
        s.tt_alive ? (s.tt_acked ? "CONFIRMED" : "online") : "OFFLINE",
        s.dosi_alive ? (s.dosi_acked ? "CONFIRMED" : "online") : "OFFLINE",
        s.delivered_x10 / 10, s.delivered_x10 % 10, s.target_cgy,
        s.beam_on ? "ON" : "off", s.gen, s.faults, s.deadline_met ? "PASS" : "FAIL");
    for (int i = 0; i < LOG_LINES && n < (int)sizeof snap - LOG_LEN - 2; i++)
        if (s.log[i][0])
            n += snprintf(snap + n, sizeof snap - n, "%s\n", s.log[i]);
    snap_len = n;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    if (ocb->offset == 0)
        build_snapshot();
    if ((size_t)ocb->offset >= snap_len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    size_t nbytes = snap_len - ocb->offset;
    if (nbytes > _IO_READ_GET_NBYTES(msg))
        nbytes = _IO_READ_GET_NBYTES(msg);
    SETIOV(ctp->iov, snap + ocb->offset, nbytes);
    _IO_SET_READ_NBYTES(ctp, nbytes);
    ocb->offset += nbytes;
    return _RESMGR_NPARTS(1);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char buf[256];
    size_t n = nbytes < sizeof buf - 1 ? nbytes : sizeof buf - 1;
    if (resmgr_msgget(ctp, buf, n, sizeof msg->i) == -1)
        return errno;
    buf[n] = 0;

    for (char *line = strtok(buf, "\n;"); line; line = strtok(NULL, "\n;")) {
        while (*line == ' ') line++;
        if (!*line)
            continue;
        char reply[96] = "";
        if (send_cmd(line, reply, sizeof reply) == -1)
            return EHOSTDOWN;
        fprintf(stderr, "linacfs: %s -> %s\n", line, reply);
    }
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(0);
}

int main(void)
{
    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return 1;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &iofuncs);
    iofuncs.read  = io_read;
    iofuncs.write = io_write;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    if (resmgr_attach(dpp, &rattr, "/dev/linac", _FTYPE_ANY, 0,
                      &cfuncs, &iofuncs, &attr) == -1) {
        perror("resmgr_attach");
        return 1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    fprintf(stderr, "linacfs: serving /dev/linac\n");
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            perror("dispatch_block");
            return 1;
        }
        dispatch_handler(ctp);
    }
}
