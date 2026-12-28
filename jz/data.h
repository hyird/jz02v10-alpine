// IPv4/IPv6 are two independent calls sharing one BAM-DMUX netdev.
static gboolean bind_wds(Family *f)
{
    g_autoptr(GError) err = NULL;
    g_autoptr(QmiMessageWdsBindDataPortInput) b = qmi_message_wds_bind_data_port_input_new();
    qmi_message_wds_bind_data_port_input_set_data_port(b, QMI_SIO_PORT_A2_MUX_RMNET0 + port, NULL);
    CALL(r, WdsBindDataPort, wds_bind_data_port, f->w, b, 6);
    if (!r_ok) {
        if (!g_error_matches(err, QMI_PROTOCOL_ERROR, QMI_PROTOCOL_ERROR_DEVICE_UNSUPPORTED))
            FAILED("BindDataPort");
        g_clear_error(&err);
        g_autoptr(QmiMessageWdsBindMuxDataPortInput) m =
            qmi_message_wds_bind_mux_data_port_input_new();
        qmi_message_wds_bind_mux_data_port_input_set_endpoint_info(
            m, QMI_DATA_ENDPOINT_TYPE_BAM_DMUX, port, NULL);
        qmi_message_wds_bind_mux_data_port_input_set_mux_id(m, QMI_DEVICE_MUX_ID_UNBOUND, NULL);
        CALL(mux, WdsBindMuxDataPort, wds_bind_mux_data_port, f->w, m, 6);
        if (!mux_ok)
            FAILED("BindMuxDataPort");
        f->binding = "bam-dmux";
    } else
        f->binding = "sio";
    g_autoptr(QmiMessageWdsSetIpFamilyInput) in = qmi_message_wds_set_ip_family_input_new();
    qmi_message_wds_set_ip_family_input_set_preference(in, f->ip, NULL);
    CALL(out, WdsSetIpFamily, wds_set_ip_family, f->w, in, 5);
    if (!out_ok)
        FAILED("SetIpFamily");
    LOG("IPv%d bound %s port=%d", f->ip, f->binding, port);
    return TRUE;
}
static gboolean start_call(Family *f)
{
    g_autoptr(GError) err = NULL;
    g_autoptr(QmiMessageWdsStartNetworkInput) in = qmi_message_wds_start_network_input_new();
    if (*apn && !qmi_message_wds_start_network_input_set_apn(in, apn, &err))
        FAILED("APN");
    qmi_message_wds_start_network_input_set_ip_family_preference(in, f->ip, NULL);
    CALL(o, WdsStartNetwork, wds_start_network, f->w, in, 35);
    if (!o_ok) {
        QmiWdsCallEndReason why = 0;
        if (o)
            qmi_message_wds_start_network_output_get_call_end_reason(o, &why, NULL);
        LOG("IPv%d start failed (error=%d reason=%d)", f->ip, err ? err->code : 0, why);
        return FALSE;
    }
    return qmi_message_wds_start_network_output_get_packet_data_handle(o, &f->handle, NULL) &&
           f->handle;
}
static int packet_status(Family *f)
{
    g_autoptr(GError) err = NULL;
    CALL(o, WdsGetPacketServiceStatus, wds_get_packet_service_status, f->w, NULL, 5);
    QmiWdsConnectionStatus status;
    if (!o_ok ||
        !qmi_message_wds_get_packet_service_status_output_get_connection_status(o, &status, NULL))
        return -1;
    return status == QMI_WDS_CONNECTION_STATUS_DISCONNECTED ? 0
           : status == QMI_WDS_CONNECTION_STATUS_CONNECTED  ? 1
                                                            : -1;
}
static gboolean stop_call(Family *f)
{
    g_autoptr(GError) err = NULL;
    g_autoptr(QmiMessageWdsStopNetworkInput) in = qmi_message_wds_stop_network_input_new();
    qmi_message_wds_stop_network_input_set_packet_data_handle(in, f->handle, NULL);
    CALL(o, WdsStopNetwork, wds_stop_network, f->w, in, 12);
    if (o_ok || g_error_matches(err, QMI_PROTOCOL_ERROR, QMI_PROTOCOL_ERROR_NO_EFFECT) ||
        packet_status(f) == 0)
        return TRUE;
    FAILED("StopNetwork");
}
static gboolean ip4(guint32 a, char *s)
{
    a = htonl(a);
    return a && inet_ntop(AF_INET, &a, s, 64);
}
static gboolean ip6(GArray *a, char *s)
{
    if (!a || a->len != 8)
        return FALSE;
    struct in6_addr v;
    for (int i = 0; i < 8; i++) {
        guint16 x = g_array_index(a, guint16, i);
        v.s6_addr[2 * i] = x >> 8;
        v.s6_addr[2 * i + 1] = x & 255;
    }
    return !IN6_IS_ADDR_UNSPECIFIED(&v) && inet_ntop(AF_INET6, &v, s, 64);
}
static gboolean settings(Family *f)
{
    g_autoptr(GError) err = NULL;
    g_autoptr(QmiMessageWdsGetCurrentSettingsInput) in =
        qmi_message_wds_get_current_settings_input_new();
    qmi_message_wds_get_current_settings_input_set_requested_settings(
        in,
        QMI_WDS_REQUESTED_SETTINGS_DNS_ADDRESS | QMI_WDS_REQUESTED_SETTINGS_IP_ADDRESS |
            QMI_WDS_REQUESTED_SETTINGS_GATEWAY_INFO | QMI_WDS_REQUESTED_SETTINGS_MTU,
        NULL);
    CALL(o, WdsGetCurrentSettings, wds_get_current_settings, f->w, in, 6);
    if (!o_ok)
        FAILED("CurrentSettings");
    guint8 p = 0;
    char a[64];
    memset(f->dns, 0, sizeof f->dns);
#define GET(x, ...) qmi_message_wds_get_current_settings_output_get_##x(o, __VA_ARGS__, NULL)
    f->mtu = 1500;
    GET(mtu, &f->mtu);
    if (f->mtu < 1280 || f->mtu > 1500)
        f->mtu = 1500;
    if (f->ip == 4) {
        guint32 addr, gw, mask, d;
        if (!GET(ipv4_address, &addr) || !GET(ipv4_gateway_address, &gw) ||
            !GET(ipv4_gateway_subnet_mask, &mask) || !mask || !ip4(addr, a) || !ip4(gw, f->gw))
            return FALSE;
        p = __builtin_popcount(mask);
        if (GET(primary_ipv4_dns_address, &d))
            ip4(d, f->dns[0]);
        if (GET(secondary_ipv4_dns_address, &d))
            ip4(d, f->dns[1]);
    } else {
        GArray *addr = NULL, *gw = NULL, *d = NULL;
        if (!GET(ipv6_address, &addr, &p) || !GET(ipv6_gateway_address, &gw, NULL) || !p ||
            p > 128 || !ip6(addr, a) || !ip6(gw, f->gw))
            return FALSE;
        if (GET(ipv6_primary_dns_address, &d))
            ip6(d, f->dns[0]);
        if (GET(ipv6_secondary_dns_address, &d))
            ip6(d, f->dns[1]);
    }
#undef GET
    g_snprintf(f->addr, sizeof f->addr, "%s/%u", a, p);
    return TRUE;
}
static gboolean ipcmd(char **args, char **out)
{
    int status;
    return g_spawn_sync(NULL, args, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, out, NULL,
                        &status, NULL) &&
           WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#define IP(...) ipcmd((char *[]){"/sbin/ip", __VA_ARGS__, NULL}, NULL)
#define IPF(f, ...) IP((f)->ip == 4 ? "-4" : "-6", __VA_ARGS__)
static gboolean routes(Family *f)
{
    char *family = f->ip == 4 ? "-4" : "-6";
    g_autofree char *r = NULL, *a = NULL;
    return ipcmd((char *[]){"/sbin/ip", family, "route", "show", "default", "dev", IFACE, NULL},
                 &r) &&
           !strstr(r, "linkdown") && strstr(r, "metric 700") && strstr(r, f->gw) &&
           ipcmd((char *[]){"/sbin/ip", family, "-o", "addr", "show", "dev", IFACE, "scope",
                            "global", NULL},
                 &a) &&
           strstr(a, f->addr) && !strstr(a, "dadfailed");
}
static void flush_net(Family *f)
{
    IPF(f, "route", "flush", "dev", IFACE);
    IPF(f, "addr", "flush", "dev", IFACE, "scope", "global");
}
static gboolean resolver(void)
{
    g_autoptr(GString) s = g_string_new("# jz-wwan libqmi\n");
    for (int i = 0; i < 2; i++)
        if (links[i].ready)
            for (int j = 0; j < 2; j++)
                if (*links[i].dns[j])
                    g_string_append_printf(s, "nameserver %s\n", links[i].dns[j]);
    g_autofree char *old = NULL;
    if (g_file_get_contents("/etc/resolv.conf", &old, NULL, NULL) && !strcmp(old, s->str))
        return TRUE;
    return atomic_write("/etc/resolv.conf", s->str, 0644);
}
static gboolean configure(Family *f)
{
    char mtu[16];
    Family *other = &links[f->ip == 4];
    g_snprintf(mtu, sizeof mtu, "%u", other->ready ? MIN(f->mtu, other->mtu) : f->mtu);
    if (!IP("link", "set", "dev", IFACE, "mtu", mtu, "up"))
        return FALSE;
    flush_net(f);
    if (!IPF(f, "addr", "replace", f->addr, "dev", IFACE) ||
        !IPF(f, "route", "replace", "default", "via", f->gw, "dev", IFACE, "onlink", "metric",
             "700") ||
        !routes(f)) {
        LOG("IPv%d route setup failed", f->ip);
        return FALSE;
    }
    f->ready = TRUE;
    return resolver();
}
// The 6.18 bam-dmux driver doesn't account for RX/TX in netdev stats.
// Use the two per-call WDS counters. Start a new baseline after each dial.
static uint64_t bytes[2];
static void sample(Family *f)
{
    if (!f->handle || !f->w)
        return;
    g_autoptr(GError) err = NULL;
    g_autoptr(QmiMessageWdsGetPacketStatisticsInput) in =
        qmi_message_wds_get_packet_statistics_input_new();
    qmi_message_wds_get_packet_statistics_input_set_mask(
        in,
        QMI_WDS_PACKET_STATISTICS_MASK_FLAG_TX_BYTES_OK |
            QMI_WDS_PACKET_STATISTICS_MASK_FLAG_RX_BYTES_OK,
        NULL);
    CALL(o, WdsGetPacketStatistics, wds_get_packet_statistics, f->w, in, 4);
    guint64 v[2];
    if (!o_ok || !qmi_message_wds_get_packet_statistics_output_get_rx_bytes_ok(o, &v[0], NULL) ||
        !qmi_message_wds_get_packet_statistics_output_get_tx_bytes_ok(o, &v[1], NULL)) {
        if (!f->statfail)
            report("WDS statistics", err);
        f->statfail = TRUE;
        return;
    }
    f->statfail = FALSE;
    for (int i = 0; i < 2; i++) {
        if (f->baseline)
            bytes[i] += v[i] >= f->last[i] ? v[i] - f->last[i] : v[i];
        f->last[i] = v[i];
    }
    f->baseline = TRUE;
}
static gboolean down(Family *f)
{
    sample(f);
    if (f->handle && !stop_call(f))
        return FALSE;
    f->handle = 0;
    f->baseline = FALSE;
    if (f->w) {
        release_client((QmiClient *)f->w);
        f->w = NULL;
    }
    f->ready = FALSE;
    f->misses = 0;
    flush_net(f);
    resolver();
    return TRUE;
}
static gboolean disconnect_all(void)
{
    gboolean ok = TRUE;
    for (int i = 0; i < 2; i++) {
        if (!down(&links[i]))
            ok = FALSE;
        links[i].retry = 0;
        links[i].failures = 0;
    }
    if (ok)
        IP("link", "set", "dev", IFACE, "down");
    return ok;
}
static gboolean dial(Family *f)
{
    if (done || fatal)
        return FALSE;
    if (f->w && !down(f))
        return FALSE;
    if (!IP("link", "set", "dev", IFACE, "up"))
        return FALSE;
    f->w = (QmiClientWds *)alloc_client(QMI_SERVICE_WDS);
    if (f->w && bind_wds(f) && start_call(f)) {
        for (int j = 0; j < 4 && !done; j++) {
            if (packet_status(f) == 1 && settings(f) && configure(f)) {
                sample(f);
                f->misses = f->failures = 0;
                f->retry = 0;
                LOG("IPv%d ready mtu=%u", f->ip, f->mtu);
                return TRUE;
            }
            g_usleep(700000);
        }
    }
    down(f);
    f->failures = MIN(f->failures + 1, 6);
    f->retry = now() + MIN(5L << (f->failures - 1), f->ip == 4 ? 60 : 180);
    LOG("IPv%d retry scheduled", f->ip);
    return FALSE;
}
static gboolean connect_all(void)
{
    if (!links[0].ready)
        dial(&links[0]);
    if (!links[1].ready)
        dial(&links[1]);
    return links[0].ready || links[1].ready;
}
static gboolean healthy(int need)
{
    for (int i = 0; i < 2; i++)
        if (need & (1 << i)) {
            Family *f = &links[i];
            if (!f->ready || packet_status(f) != 1 || !routes(f))
                return FALSE;
        }
    return TRUE;
}
static void maintain(void)
{
    if (access(PORT, F_OK) || access(SYS "dev_port", F_OK)) {
        fatal = TRUE;
        return;
    }
    if (paused)
        return;
    int registered = -1;
    for (int i = 0; i < 2 && !done && !fatal; i++) {
        Family *f = &links[i];
        if (f->ready) {
            int state = packet_status(f);
            if (state == 1) {
                f->misses = 0;
                if (routes(f))
                    continue;
                if (settings(f) && configure(f)) {
                    LOG("IPv%d routes repaired", f->ip);
                    continue;
                }
            } else if (state < 0 && ++f->misses < 3)
                continue;
            LOG("IPv%d link lost", f->ip);
            if (!down(f))
                continue;
        }
        if (f->retry > now())
            continue;
        if (registered < 0)
            registered = serving();
        if (registered)
            dial(f);
    }
}
