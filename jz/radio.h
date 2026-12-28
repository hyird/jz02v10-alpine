// All RPC timeouts are finite. Never print QMI payloads, card data or APN.
static GAsyncResult *result;
static int transport_errors;
static void complete(GObject *o, GAsyncResult *r, gpointer data) { result = g_object_ref(r); }
static GAsyncResult *wait_result(void)
{
    while (!result)
        g_main_context_iteration(NULL, TRUE);
    return g_steal_pointer(&result);
}
static void report(const char *op, GError *e)
{
    LOG("%s failed (%s/%d)", op, e ? g_quark_to_string(e->domain) : "invalid-output",
        e ? e->code : 0);
}
#define FINISH(fn, obj, err)                                                                       \
    ({                                                                                             \
        g_autoptr(GAsyncResult) r_ = wait_result();                                                \
        fn##_finish(obj, r_, err);                                                                 \
    })
#define RPC(fn, obj, in, secs)                                                                     \
    ({                                                                                             \
        fn(obj, in, secs, NULL, complete, NULL);                                                   \
        FINISH(fn, obj, &err);                                                                     \
    })
#define CALL(name, Type, op, obj, in, secs)                                                        \
    g_autoptr(QmiMessage##Type##Output) name = RPC(qmi_client_##op, obj, in, secs);                \
    gboolean name##_ok = name && qmi_message_##op##_output_get_result(name, &err);                 \
    if (!name) {                                                                                   \
        if (++transport_errors >= 4)                                                               \
            fatal = TRUE;                                                                          \
    } else                                                                                         \
        transport_errors = 0
#define FAILED(op)                                                                                 \
    do {                                                                                           \
        report(op, err);                                                                           \
        return FALSE;                                                                              \
    } while (0)
static QmiClient *alloc_client(QmiService svc)
{
    g_autoptr(GError) err = NULL;
    qmi_device_allocate_client(dev, svc, QMI_CID_NONE, 8, NULL, complete, NULL);
    QmiClient *c = FINISH(qmi_device_allocate_client, dev, &err);
    if (!c)
        report(qmi_service_get_string(svc), err);
    return c;
}
static void release_client(QmiClient *c)
{
    if (!c)
        return;
    qmi_device_release_client(dev, c, QMI_DEVICE_RELEASE_CLIENT_FLAGS_RELEASE_CID, 3, NULL,
                              complete, NULL);
    (void)FINISH(qmi_device_release_client, dev, NULL);
    g_object_unref(c);
}
static gboolean online(void)
{
    g_autoptr(GError) err = NULL;
    CALL(out, DmsGetOperatingMode, dms_get_operating_mode, dms, NULL, 5);
    QmiDmsOperatingMode m;
    if (!out_ok || !qmi_message_dms_get_operating_mode_output_get_mode(out, &m, NULL))
        FAILED("DMS mode");
    if (m == QMI_DMS_OPERATING_MODE_ONLINE)
        return TRUE;
    // MSM8916 reports mode 5 even after several minutes on a fresh boot.
    // Request ONLINE only at service start or explicit recovery.
    if (done)
        return FALSE;
    if (m != QMI_DMS_OPERATING_MODE_SHUTTING_DOWN && m != QMI_DMS_OPERATING_MODE_LOW_POWER &&
        m != QMI_DMS_OPERATING_MODE_PERSISTENT_LOW_POWER) {
        LOG("DMS unavailable mode=%d", m);
        return FALSE;
    }
    g_autoptr(QmiMessageDmsSetOperatingModeInput) in =
        qmi_message_dms_set_operating_mode_input_new();
    qmi_message_dms_set_operating_mode_input_set_mode(in, QMI_DMS_OPERATING_MODE_ONLINE, NULL);
    for (int i = 0; !done && i < 8; i++) {
        CALL(set, DmsSetOperatingMode, dms_set_operating_mode, dms, in, 12);
        if (set_ok || g_error_matches(err, QMI_PROTOCOL_ERROR, QMI_PROTOCOL_ERROR_NO_EFFECT))
            return TRUE;
        if (!g_error_matches(err, QMI_PROTOCOL_ERROR, QMI_PROTOCOL_ERROR_DEVICE_NOT_READY))
            FAILED("DMS online");
        g_clear_error(&err);
        g_usleep(1000000);
    }
    return FALSE;
}
static QmiClientWda *wda;
static gboolean raw_data(void)
{
    g_autoptr(GError) err = NULL;
    wda = (QmiClientWda *)alloc_client(QMI_SERVICE_WDA);
    if (!wda)
        return FALSE;
    QmiWdaLinkLayerProtocol llp = 0;
    gboolean qos = FALSE;
    g_autoptr(QmiMessageWdaGetDataFormatInput) get = qmi_message_wda_get_data_format_input_new();
    qmi_message_wda_get_data_format_input_set_endpoint_info(get, QMI_DATA_ENDPOINT_TYPE_BAM_DMUX,
                                                            port, NULL);
    CALL(g, WdaGetDataFormat, wda_get_data_format, wda, get, 6);
    if (g_ok) {
        qmi_message_wda_get_data_format_output_get_link_layer_protocol(g, &llp, NULL);
        qmi_message_wda_get_data_format_output_get_qos_format(g, &qos, NULL);
        LOG("WDA initial llp=%u qos=%d", llp, qos);
    } else {
        report("WDA get", err);
        g_clear_error(&err);
    }
    g_autoptr(QmiMessageWdaSetDataFormatInput) in = qmi_message_wda_set_data_format_input_new();
    qmi_message_wda_set_data_format_input_set_endpoint_info(in, QMI_DATA_ENDPOINT_TYPE_BAM_DMUX,
                                                            port, NULL);
    qmi_message_wda_set_data_format_input_set_link_layer_protocol(
        in, QMI_WDA_LINK_LAYER_PROTOCOL_RAW_IP, NULL);
    qmi_message_wda_set_data_format_input_set_qos_format(in, FALSE, NULL);
    qmi_message_wda_set_data_format_input_set_uplink_data_aggregation_protocol(
        in, QMI_WDA_DATA_AGGREGATION_PROTOCOL_DISABLED, NULL);
    qmi_message_wda_set_data_format_input_set_downlink_data_aggregation_protocol(
        in, QMI_WDA_DATA_AGGREGATION_PROTOCOL_DISABLED, NULL);
    CALL(o, WdaSetDataFormat, wda_set_data_format, wda, in, 6);
    if (!o_ok)
        FAILED("WDA set");
    if (!qmi_message_wda_set_data_format_output_get_link_layer_protocol(o, &llp, NULL) ||
        llp != QMI_WDA_LINK_LAYER_PROTOCOL_RAW_IP)
        return FALSE;
    LOG("WDA raw IP confirmed");
    return TRUE;
}
static gboolean open_radio(void)
{
    g_autoptr(GFile) f = g_file_new_for_path(PORT);
    g_autoptr(GError) err = NULL;
    qmi_device_new(f, NULL, complete, NULL);
    g_autoptr(GAsyncResult) r = wait_result();
    dev = qmi_device_new_finish(r, &err);
    if (!dev)
        FAILED("device");
    qmi_device_open(dev, QMI_DEVICE_OPEN_FLAGS_VERSION_INFO | QMI_DEVICE_OPEN_FLAGS_SYNC, 10, NULL,
                    complete, NULL);
    if (!FINISH(qmi_device_open, dev, &err))
        FAILED("open");
    dms = (QmiClientDms *)alloc_client(QMI_SERVICE_DMS);
    nas = (QmiClientNas *)alloc_client(QMI_SERVICE_NAS);
    uim = (QmiClientUim *)alloc_client(QMI_SERVICE_UIM);
    return dms && nas && uim && online() && raw_data();
}
static void close_radio(void)
{
    if (!dev)
        return;
    release_client((QmiClient *)wda);
    release_client((QmiClient *)uim);
    release_client((QmiClient *)nas);
    release_client((QmiClient *)dms);
    if (qmi_device_is_open(dev)) {
        qmi_device_close_async(dev, 3, NULL, complete, NULL);
        (void)FINISH(qmi_device_close, dev, NULL);
    }
    g_object_unref(dev);
}
static char carrier[80], rat[32], signal_info[120];
static gboolean serving(void)
{
    g_autoptr(GError) err = NULL;
    CALL(o, NasGetServingSystem, nas_get_serving_system, nas, NULL, 5);
    QmiNasRegistrationState reg;
    QmiNasAttachState ps;
    GArray *radios = NULL;
    strcpy(carrier, "unknown");
    strcpy(rat, "unknown");
    if (!o_ok || !qmi_message_nas_get_serving_system_output_get_serving_system(o, &reg, NULL, &ps,
                                                                               NULL, &radios, NULL))
        return FALSE;
    if (radios && radios->len) {
        const char *s =
            qmi_nas_radio_interface_get_string(g_array_index(radios, QmiNasRadioInterface, 0));
        if (s)
            g_strlcpy(rat, s, sizeof rat);
    }
    guint16 mcc, mnc;
    const char *desc = NULL;
    if (qmi_message_nas_get_serving_system_output_get_current_plmn(o, &mcc, &mnc, &desc, NULL)) {
        g_snprintf(carrier, sizeof carrier, "%03u-%02u %s", mcc, mnc, desc ? desc : "");
        g_strdelimit(carrier, "\r\n\t", ' ');
    }
    return reg == QMI_NAS_REGISTRATION_STATE_REGISTERED && ps == QMI_NAS_ATTACH_STATE_ATTACHED;
}
static void measure(void)
{
    g_autoptr(GError) err = NULL;
    CALL(o, NasGetSignalInfo, nas_get_signal_info, nas, NULL, 4);
    gint8 rssi, rsrq;
    gint16 rsrp, snr;
    strcpy(signal_info, "signal=unknown");
    if (o_ok && qmi_message_nas_get_signal_info_output_get_lte_signal_strength(o, &rssi, &rsrq,
                                                                               &rsrp, &snr, NULL))
        g_snprintf(signal_info, sizeof signal_info,
                   "rssi_dbm=%d rsrp_dbm=%d rsrq_db=%d snr_db=%.1f", rssi, rsrp, rsrq, snr / 10.0);
}
// 0 means absent, -1 means an uncertain reading, 1 means present.
static int card(void)
{
    g_autoptr(GError) err = NULL;
    CALL(o, UimGetCardStatus, uim_get_card_status, uim, NULL, 4);
    GArray *cards = NULL;
    if (!o_ok ||
        !qmi_message_uim_get_card_status_output_get_card_status(o, NULL, NULL, NULL, NULL, &cards,
                                                                NULL) ||
        !cards || !cards->len)
        return -1;
    QmiUimCardState state =
        g_array_index(cards, QmiMessageUimGetCardStatusOutputCardStatusCardsElement, 0).card_state;
    if (state == QMI_UIM_CARD_STATE_PRESENT)
        return 1;
    if (state == QMI_UIM_CARD_STATE_ABSENT)
        return 0;
    return -1;
}
