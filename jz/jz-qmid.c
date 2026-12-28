// JZ02_V10. One owner of the internal QMI control port, no QMI proxy.
// The socket loop runs transactions serially. GLib callbacks only complete an
// individual RPC, never start a competing connection.
#define _GNU_SOURCE
#include <libqmi-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <inttypes.h>
#include <arpa/inet.h>
#include <sys/un.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <syslog.h>
#include <ifaddrs.h>
#include <net/if.h>

#define IFACE "wwan0"
#define SYS "/sys/class/net/" IFACE "/"
#define PORT "/dev/wwan0qmi0"
#define CFG "/etc/jz02/"
#define SOCK "/run/jz-qmid.sock"
#define PAUSE "/run/jz-wwan.paused"
#define TRAFFIC "/run/jz-qmi.bytes"
#define LOG(...)                                                                                   \
    do {                                                                                           \
        fprintf(stderr, __VA_ARGS__);                                                              \
        fputc('\n', stderr);                                                                       \
        syslog(LOG_NOTICE, __VA_ARGS__);                                                           \
    } while (0)
static volatile sig_atomic_t done;
static void quit(int sig) { done = 1; }
static long now(void) { return g_get_monotonic_time() / G_TIME_SPAN_SECOND; }
static int port;
static gboolean paused, fatal;
static QmiDevice *dev;
static QmiClientNas *nas;
static QmiClientUim *uim;
static QmiClientDms *dms;
typedef struct {
    int ip;
    QmiClientWds *w;
    guint32 handle, mtu;
    char addr[64], gw[64], dns[2][64];
    const char *binding;
    long retry;
    int failures, misses;
    gboolean ready, baseline, statfail;
    guint64 last[2];
} Family;
static Family links[2] = {{.ip = 4}, {.ip = 6}};
static char apn[101];
static gboolean readval(const char *path, char *b, size_t size)
{
    g_autofree char *s = NULL;
    *b = 0;
    if (!g_file_get_contents(path, &s, NULL, NULL))
        return FALSE;
    return g_strlcpy(b, g_strstrip(s), size) < size;
}
static gboolean atomic_write(const char *path, const char *s, int mode)
{
    g_autofree char *tmp = g_strconcat(path, ".XXXXXX", NULL);
    int fd = g_mkstemp_full(tmp, O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0)
        return FALSE;
    gboolean ok = write(fd, s, strlen(s)) == (ssize_t)strlen(s) && !fchmod(fd, mode) && !fsync(fd);
    if (close(fd) || !ok || rename(tmp, path)) {
        unlink(tmp);
        return FALSE;
    }
    g_autofree char *parent = g_path_get_dirname(path);
    int d = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (d >= 0) {
        fsync(d);
        close(d);
    }
    return TRUE;
}
static gboolean board(void)
{
    g_autofree char *b = NULL;
    gsize n;
    if (!g_file_get_contents("/sys/firmware/devicetree/base/compatible", &b, &n, NULL))
        return FALSE;
    for (size_t i = 0; i < n; i += strlen(b + i) + 1)
        if (!strcmp(b + i, "thwc,jz02v10"))
            return TRUE;
    return FALSE;
}
static gboolean valid_apn(const char *s)
{
    if (!*s)
        return TRUE;
    if (strlen(s) > 100 || !g_ascii_isalnum(*s))
        return FALSE;
    for (; *s; s++)
        if (!g_ascii_isalnum(*s) && *s != '.' && *s != '-')
            return FALSE;
    return g_ascii_isalnum(s[-1]);
}
static gboolean load_apn(void)
{
    const char *path = CFG "apn-external";
    *apn = 0;
    return (!g_file_test(path, G_FILE_TEST_EXISTS) || readval(path, apn, sizeof apn)) &&
           valid_apn(apn);
}
static gboolean save_apn(const char *s)
{
    g_autofree char *line = g_strconcat(s, "\n", NULL);
    return atomic_write(CFG "apn-external", line, 0600);
}
#include "radio.h"
#include "data.h"
#include "usb.h"
#include "control.h"
