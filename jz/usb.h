// One configfs gadget, with ACM always present and optional USB networking.
// Serial management does not depend on cellular registration or DHCP.
#include <sys/mount.h>
#define GADGET "/sys/kernel/config/usb_gadget/jz02"
static int attr(const char *path, const char *value)
{
    g_autofree char *line = g_strconcat(value, "\n", NULL);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        perror(path);
        return -1;
    }
    gboolean ok = write(fd, line, strlen(line)) == (ssize_t)strlen(line);
    if (!ok)
        perror(path);
    return close(fd) || !ok ? -1 : 0;
}
static int usb_link(const char *path, const char *link)
{
    if (g_file_test(link, G_FILE_TEST_IS_SYMLINK))
        return 0;
    return symlink(path, link);
}
#define MODE CFG "rndis"
#define ACM "configs/c.1/acm.GS0"
#define RNDIS "configs/c.1/rndis.usb0"
static gboolean rndis_enabled(void)
{
    char v[16];
    return !readval(MODE, v, sizeof v) || strcmp(v, "off");
}
static int remove_link(const char *path)
{
    return unlink(path) && errno != ENOENT;
}
static int bind_gadget(gboolean net)
{
    char udc[80] = "";
    if (!readval("UDC", udc, sizeof udc))
        return 1;
    if (*udc && attr("UDC", ""))
        return 1;
    // Remove both links to keep RNDIS first when Windows enumerates a composite.
    if (remove_link("os_desc/c.1") || remove_link(ACM) || remove_link(RNDIS))
        return 1;
    if (!net && rmdir("functions/rndis.usb0") && errno != ENOENT)
        return 1;
    const char *fields[][2] = {
        {"idVendor", "0x1d6b"},
        {"idProduct", net ? "0x0104" : "0x0106"},
        {"bcdUSB", "0x0200"}, {"bcdDevice", "0x0200"},
        {"bDeviceClass", net ? "0xef" : "0x02"},
        {"bDeviceSubClass", "0x02"}, {"bDeviceProtocol", "0x01"},
        {"strings/0x409", NULL}, {"configs/c.1/strings/0x409", NULL},
        {"strings/0x409/manufacturer", "Alpine"},
        {"strings/0x409/product", "JZ02-V10"},
        {"strings/0x409/serialnumber", "JZ02ALPINE02"},
        {"configs/c.1/strings/0x409/configuration", net ? "RNDIS + ACM" : "ACM"},
        {"configs/c.1/MaxPower", "250"}, {"functions/acm.GS0", NULL},
        {"os_desc/use", net ? "1" : "0"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(fields); i++) {
        const char *p = fields[i][0], *v = fields[i][1];
        if (v ? attr(p, v) : g_mkdir_with_parents(p, 0755))
            return 1;
    }
    if (net && (g_mkdir_with_parents("functions/rndis.usb0", 0755) ||
                attr("functions/rndis.usb0/host_addr", "02:02:10:68:00:02") ||
                attr("functions/rndis.usb0/dev_addr", "02:02:10:68:00:01") ||
                attr("os_desc/b_vendor_code", "0xcd") ||
                attr("os_desc/qw_sign", "MSFT100") ||
                attr("functions/rndis.usb0/os_desc/interface.rndis/compatible_id", "RNDIS") ||
                attr("functions/rndis.usb0/os_desc/interface.rndis/sub_compatible_id", "5162001") ||
                usb_link(GADGET "/functions/rndis.usb0", RNDIS) ||
                usb_link(GADGET "/configs/c.1", "os_desc/c.1")))
        return 1;
    if (usb_link(GADGET "/functions/acm.GS0", ACM))
        return 1;
    for (int i = 0; i < 20; i++) {
        g_autoptr(GDir) d = g_dir_open("/sys/class/udc", 0, NULL);
        const char *controller = d ? g_dir_read_name(d) : NULL;
        if (controller) {
            if (attr("UDC", controller))
                return 1;
            for (int k = 0; k < 50; k++) {
                if (access("/dev/ttyGS0", F_OK) == 0 && (!net || if_nametoindex("usb0")))
                    return net && !(IP("link", "set", "dev", "usb0", "up") &&
                                    IP("addr", "replace", "192.168.68.1/24", "dev", "usb0"));
                g_usleep(100000);
            }
            return 1;
        }
        sleep(1);
    }
    return 1;
}
static int usb_prepare(void)
{
    if (!board())
        return 1;
    if (access("/sys/kernel/config/usb_gadget", F_OK) &&
        mount("none", "/sys/kernel/config", "configfs", 0, NULL) && errno != EBUSY)
        return 1;
    int lock = open("/run/jz-usb.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
        return 1;
    return g_mkdir_with_parents(GADGET, 0755) || chdir(GADGET);
}
static int usb_init(void)
{
    char udc[80];
    if (usb_prepare() || !readval("UDC", udc, sizeof udc))
        return 1;
    if (*udc)
        return access("/dev/ttyGS0", F_OK) != 0;
    return bind_gadget(rndis_enabled());
}
static gboolean set_ssh(gboolean net)
{
    char *op = net ? "add" : "del", *act = net ? "start" : "stop";
    if (net != (access("/etc/runlevels/default/sshd", F_OK) == 0) &&
        !ipcmd((char *[]){"/sbin/rc-update", op, "sshd", "default", NULL}, NULL))
        return FALSE;
    return ipcmd((char *[]){"/sbin/rc-service", "sshd", act, NULL}, NULL);
}
static int switch_rndis(gboolean net)
{
    if (usb_prepare() || access("/dev/ttyGS0", F_OK))
        return 1;
    gboolean old = g_file_test(RNDIS, G_FILE_TEST_IS_SYMLINK);
    if (net == old)
        return 0;
    if (net && !ipcmd((char *[]){"/usr/sbin/nft", "-f", CFG "usb.nft", NULL}, NULL))
        return 1;
    // The requesting terminal may disappear. Complete or roll back independently.
    puts("Re-enumerating USB. Reopen the serial port after the switch.");
    fflush(stdout);
    if (daemon(1, 0))
        return 1;
    signal(SIGHUP, SIG_IGN);
    g_usleep(500000);
    if ((!net && !set_ssh(FALSE)) || bind_gadget(net) || (net && !set_ssh(TRUE)) ||
        !atomic_write(MODE, net ? "on\n" : "off\n", 0600)) {
        syslog(LOG_ERR, "USB switch failed, restoring previous configuration");
        if (bind_gadget(old) || !set_ssh(old))
            syslog(LOG_ERR, "USB restore failed, restart the device");
        return 1;
    }
    syslog(LOG_NOTICE, "RNDIS %s, serial console active", net ? "on" : "off");
    return 0;
}
static int usb_info(void)
{
    char udc[80], state[32] = "unknown";
    if (!readval(GADGET "/UDC", udc, sizeof udc) || !*udc) {
        puts("usb=unbound");
        return 1;
    }
    g_autofree char *p = g_strconcat("/sys/class/udc/", udc, "/state", NULL);
    readval(p, state, sizeof state);
    gboolean net = g_file_test(GADGET "/" RNDIS, G_FILE_TEST_IS_SYMLINK);
    printf("usb=%s udc=%s serial=ttyGS0 rndis=%s\n", state, udc, net ? "on" : "off");
    return access("/dev/ttyGS0", F_OK) || (net && !if_nametoindex("usb0"));
}
