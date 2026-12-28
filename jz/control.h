// Per-boot totals in tmpfs. Preserve across supervised restarts.
static void counters(void)
{
    for (int i = 0; i < 2; i++)
        sample(&links[i]);
    g_autofree char *s = g_strdup_printf("%" PRIu64 " %" PRIu64 "\n", bytes[0], bytes[1]);
    atomic_write(TRAFFIC, s, 0600);
}
static void resume_counters(void)
{
    FILE *f = fopen(TRAFFIC, "r");
    if (f) {
        if (fscanf(f, "%" SCNu64 " %" SCNu64, &bytes[0], &bytes[1]) != 2)
            bytes[0] = bytes[1] = 0;
        fclose(f);
    }
    counters();
}
static gboolean change_apn(const char *value, GString *s)
{
    if (!valid_apn(value))
        return FALSE;
    if (paused) {
        if (!save_apn(value))
            return FALSE;
        strcpy(apn, value);
        return TRUE;
    }
    if (!strcmp(apn, value))
        return TRUE;
    char old[sizeof apn];
    strcpy(old, apn);
    int need = (links[0].ready ? 1 : 0) | (links[1].ready ? 2 : 0);
    if (!disconnect_all())
        return FALSE;
    strcpy(apn, value);
    if (connect_all() && healthy(need ? need : 1) && save_apn(value))
        return TRUE;
    gboolean stopped = disconnect_all();
    strcpy(apn, old);
    if (!stopped)
        fatal = TRUE;
    else
        connect_all();
    g_string_append(s, "APN rejected, previous configuration retained\n");
    return FALSE;
}
static void status(GString *s)
{
    int c = card();
    gboolean reg = serving();
    measure();
    counters();
    g_string_append_printf(s, "slot=external card=%s registered=%s operator=%s rat=%s\n%s\n",
                           c == 1   ? "present"
                           : c == 0 ? "absent"
                                    : "unknown",
                           reg ? "yes" : "no", carrier, rat, signal_info);
    g_string_append_printf(s, "interface=" IFACE " dev_port=%d auto=%s apn=%s\n", port,
                           paused ? "off" : "on", *apn ? apn : "auto");
    for (int i = 0; i < 2; i++) {
        Family *f = &links[i];
        g_string_append_printf(s, "ipv%d=%s bind=%s mtu=%u stats=%s\n", f->ip,
                               !f->ready         ? "down"
                               : healthy(1 << i) ? "up"
                                                 : "degraded",
                               f->binding ? f->binding : "none", f->ready ? f->mtu : 0,
                               !f->ready     ? "idle"
                               : f->statfail ? "unavailable"
                                             : "wds");
    }
    g_string_append_printf(s, "rx_bytes=%" PRIu64 " tx_bytes=%" PRIu64 "\n", bytes[0], bytes[1]);
}
static gboolean command(char *line, GString *s)
{
    g_auto(GStrv) a = g_strsplit(line, " ", -1);
    int n = g_strv_length(a);
    if (n < 1)
        return FALSE;
#ifdef JZ_TEST
    // Stop one actual WDS call without setting paused or notifying maintain().
    if (n == 1 && (!strcmp(a[0], "test-loss4") || !strcmp(a[0], "test-loss6"))) {
        Family *f = &links[a[0][9] == '6'];
        return f->ready && stop_call(f) && packet_status(f) == 0;
    }
#endif
    if (n == 1 && !strcmp(a[0], "status")) {
        status(s);
        return TRUE;
    }
    if (n == 1 && !strcmp(a[0], "disconnect")) {
        if (!atomic_write(PAUSE, "paused\n", 0600))
            return FALSE;
        paused = TRUE;
        if (!disconnect_all()) {
            fatal = TRUE;
            return FALSE;
        }
        return TRUE;
    }
    if (n == 2 && !strcmp(a[0], "apn"))
        return change_apn(!strcmp(a[1], "auto") ? "" : a[1], s);
    if ((n == 1 || n == 2) && !strcmp(a[0], "connect")) {
        if (n == 2 && !valid_apn(a[1]))
            return FALSE;
        if (unlink(PAUSE) && errno != ENOENT)
            return FALSE;
        paused = FALSE;
        if (n == 2 && !change_apn(a[1], s))
            return FALSE;
        return connect_all() && healthy(links[0].ready ? 1 : 2);
    }
    if (n == 1 && !strcmp(a[0], "recover")) {
        return disconnect_all() && online() && (paused || connect_all());
    }
    g_string_append(s, "invalid arguments, run jz help\n");
    return FALSE;
}
static const struct sockaddr_un sa = {.sun_family = AF_UNIX, .sun_path = SOCK};
static int client(char **args)
{
    g_autofree char *line = g_strjoinv(" ", args);
    if (!*line || strlen(line) > 200)
        return 2;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (const struct sockaddr *)&sa, sizeof sa) < 0) {
        perror("jz-qmid");
        return 1;
    }
    if (send(fd, line, strlen(line), MSG_NOSIGNAL) < 0)
        return 1;
    char buf[2048];
    ssize_t len = recv(fd, buf, sizeof buf - 1, 0);
    if (len < 1)
        return 1;
    buf[len] = 0;
    printf("%s", buf);
    return strncmp(buf, "OK\n", 3) != 0;
}
static void handle(int server)
{
    int fd = accept4(server, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0)
        return;
    struct ucred cred;
    socklen_t len = sizeof cred;
    struct timeval tv = {.tv_sec = 2};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (!getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) && !cred.uid) {
        char buf[202];
        ssize_t size = recv(fd, buf, sizeof buf, MSG_TRUNC);
        if (size > 0 && size <= 200) {
            buf[size] = 0;
            g_autoptr(GString) s = g_string_new(NULL);
            gboolean ok = command(buf, s);
            g_string_prepend(s, ok ? "OK\n" : "ERROR\n");
            send(fd, s->str, s->len, MSG_NOSIGNAL);
        }
    }
    close(fd);
}
static gboolean exclusive(void)
{
    // A CTL sync must never reset clients belonging to another manager.
    g_autoptr(GDir) proc = g_dir_open("/proc", 0, NULL);
    if (!proc)
        return FALSE;
    const char *pid;
    while ((pid = g_dir_read_name(proc))) {
        if (!g_ascii_isdigit(*pid))
            continue;
        g_autofree char *dir = g_strconcat("/proc/", pid, "/fd", NULL);
        g_autoptr(GDir) fds = g_dir_open(dir, 0, NULL);
        if (!fds)
            continue;
        const char *fd;
        while ((fd = g_dir_read_name(fds))) {
            g_autofree char *path = g_build_filename(dir, fd, NULL);
            g_autofree char *link = g_file_read_link(path, NULL);
            if (link && !strcmp(link, PORT))
                return FALSE;
        }
    }
    return TRUE;
}
static gboolean hardware(void)
{
    char b[32];
    g_autofree char *driver = g_file_read_link(SYS "device/driver", NULL);
    if (!driver || !g_str_has_suffix(driver, "/bam-dmux") || access(PORT, R_OK | W_OK) ||
        !readval(SYS "dev_port", b, sizeof b) || strlen(b) != 1 || *b < '0' || *b > '7')
        return FALSE;
    port = *b - '0';
    return TRUE;
}
int main(int argc, char **argv)
{
    if (argc < 2 || !strcmp(argv[1], "help") || !strcmp(argv[1], "--help")) {
        puts("jz status | connect [APN] | disconnect | recover\n"
             "jz apn [APN|auto] | usb [init] | rndis [on|off]\n"
             "OpenRC: jz daemon");
        return 0;
    }
    if (geteuid())
        return 2;
    if (!strcmp(argv[1], "rndis")) {
        if (argc == 2)
            return usb_info();
        if (argc != 3 || (strcmp(argv[2], "on") && strcmp(argv[2], "off")))
            return 2;
        return switch_rndis(!strcmp(argv[2], "on"));
    }
    if (!strcmp(argv[1], "usb")) {
        if (argc == 2)
            return usb_info();
        return argc == 3 && !strcmp(argv[2], "init") ? usb_init() : 2;
    }
    if (!strcmp(argv[1], "apn") && argc == 2) {
        if (!load_apn())
            return 1;
        puts(*apn ? apn : "auto");
        return 0;
    }
    umask(0077);
    if (strcmp(argv[1], "daemon")) {
        if (argc == 2 && !strcmp(argv[1], "status"))
            usb_info();
        return client(argv + 1);
    }
    if (argc != 2)
        return 2;
    int lock = open("/run/jz-qmi.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) || !board())
        return 2;
    setrlimit(RLIMIT_CORE, &(struct rlimit){0, 0});
    signal(SIGTERM, quit);
    signal(SIGINT, quit);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    openlog("jz-qmid", LOG_PID, LOG_DAEMON);
    if (!hardware() || !exclusive() || !load_apn())
        return 2;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    unlink(SOCK);
    if (fd < 0 || bind(fd, (const struct sockaddr *)&sa, sizeof sa) || chmod(SOCK, 0600) ||
        listen(fd, 6))
        return 2;
    paused = !access(PAUSE, F_OK);
    if (!open_radio()) {
        close_radio();
        unlink(SOCK);
        return 1;
    }
    LOG("direct QMI ready external dev_port=%d", port);
    resume_counters();
    for (int i = 0; i < 2; i++)
        flush_net(&links[i]);
    resolver();
    long next = 0, stats = 0;
    while (!done && !fatal) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        if (now() >= next) {
            maintain();
            next = now() + 8;
        }
        if (now() >= stats) {
            counters();
            stats = now() + 60;
        }
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 500) > 0 && (p.revents & POLLIN) && !done && !fatal)
            handle(fd);
    }
    unlink(SOCK);
    close(fd);
    counters();
    disconnect_all();
    close_radio();
    close(lock);
    return fatal ? 1 : 0;
}
