/**
 * @copyright Copyright (c) 2022, Alibaba Group Holding Limited
 */

#include <CUnit/CUnit.h>

#include <xquic/xquic.h>
#include <xquic/xqc_http3.h>
#include "xqc_common_test.h"
#include "src/common/xqc_object_manager.h"
#include "src/common/xqc_rbtree.h"
#include "src/common/xqc_fifo.h"
#include "src/transport/xqc_conn.h"

#include "src/common/xqc_log_event_callback.h"
#include "src/transport/xqc_send_ctl.h"
#include "src/congestion_control/xqc_bbr.h"

static void
capture_qlog(qlog_event_importance_t importance, const void *buf, size_t size, void *data)
{
    char *output = data;
    CU_ASSERT_FATAL(size < XQC_MAX_LOG_LEN);
    memcpy(output, buf, size);
    output[size] = 0;
}

void
xqc_test_qlog_bbr_metrics(void)
{
    char line[XQC_MAX_LOG_LEN] = {0};
    xqc_log_callbacks_t callbacks = {.xqc_qlog_event_write = capture_qlog};
    xqc_log_t log = {.log_event = 1, .qlog_importance = EVENT_IMPORTANCE_EXTRA,
                     .log_callbacks = &callbacks, .user_data = line};
    xqc_bbr_t bbr = {.min_rtt = 69418};
    xqc_cong_ctrl_callback_t cc = xqc_bbr_cb;
    xqc_send_ctl_t ctl = {.ctl_cong_callback = &cc, .ctl_cong = &bbr,
        .ctl_srtt = 83000, .ctl_latest_rtt = 80123, .ctl_rttvar = 4321,
        .ctl_pto_count = 0, .ctl_send_count = 103, .ctl_lost_count = 5,
        .ctl_tlp_count = 2, .ctl_recv_count = 97};

    xqc_log_REC_METRICS_UPDATED_callback(&log, __func__, &ctl);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|srtt:83000|latest_rtt:80123|ctl_rttvar:4321|"
        "pto_count:0|min_rtt:69418|send:103|lost:5|tlp:2|recv:97|"));

    ctl.ctl_pto_count = 1;
    ctl.ctl_rttvar = 4294967301ULL;
    xqc_log_REC_METRICS_UPDATED_callback(&log, __func__, &ctl);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|ctl_rttvar:4294967301|pto_count:1|min_rtt:69418|"));
}

void
xqc_test_qlog_recovery(void)
{
    char line[XQC_MAX_LOG_LEN] = {0};
    xqc_log_callbacks_t callbacks = {.xqc_qlog_event_write = capture_qlog};
    xqc_engine_t engine = {0};
    xqc_log_t log = {.log_event = 1, .qlog_importance = EVENT_IMPORTANCE_EXTRA,
        .log_callbacks = &callbacks, .user_data = line, .engine = &engine};
    xqc_connection_t conn = {.log = &log};
    xqc_send_ctl_t ctl = {.ctl_conn = &conn};
    xqc_path_ctx_t path = {.path_id = 3, .path_send_ctl = &ctl};
    xqc_packet_out_t origin = {.po_path_id = 2};
    origin.po_pkt.pkt_pns = XQC_PNS_APP_DATA;
    xqc_packet_out_t po = {.po_frame_types = XQC_FRAME_BIT_STREAM};
    po.po_pkt.pkt_num = 108;

    xqc_log_TRA_PACKET_SENT_callback(&log, __func__, &conn, &po, &path, 1, 100, 1);
    CU_ASSERT_PTR_NULL(strstr(line, "origin_pktnum"));
    po.po_path_flag = XQC_PATH_SPECIFIED_BY_PTO;
    xqc_log_TRA_PACKET_SENT_callback(&log, __func__, &conn, &po, &path, 2, 100, 1);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|probe:pto|"));
    CU_ASSERT_PTR_NULL(strstr(line, "is_retransmission"));
    po.po_origin = &origin;
    xqc_log_TRA_PACKET_SENT_callback(&log, __func__, &conn, &po, &path, 3, 100, 1);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|is_retransmission:1|origin_pktnum:0|"
        "origin_path_id:2|origin_pkt_pns:2|retransmit_reason:pto|"));
    po.po_path_flag = 0;
    origin.po_pkt.pkt_num = 9000000001ULL;
    po.po_flag = XQC_POF_LOST;
    xqc_log_TRA_PACKET_SENT_callback(&log, __func__, &conn, &po, &path, 4, 100, 1);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|origin_pktnum:9000000001|"));
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|retransmit_reason:loss|"));
    po.po_flag = XQC_POF_REINJECTED_REPLICA;
    xqc_log_TRA_PACKET_SENT_callback(&log, __func__, &conn, &po, &path, 5, 100, 1);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|retransmit_reason:reinjection|"));
    CU_ASSERT_PTR_NULL(strstr(line, "origin_pktnum"));
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|copy_of_pktnum:9000000001|"));
    po.po_flag = 0;
    xqc_log_TRA_PACKET_SENT_callback(&log, __func__, &conn, &po, &path, 6, 100, 1);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|retransmit_reason:copy|"));
    CU_ASSERT_PTR_NULL(strstr(line, "is_retransmission"));
}

void
xqc_test_qlog_send_gates(void)
{
#if defined(XQC_ENABLE_EVENT_LOG) && !defined(XQC_DISABLE_LOG)
    char line[XQC_MAX_LOG_LEN] = {0};
    xqc_log_callbacks_t callbacks = {.xqc_qlog_event_write = capture_qlog};
    xqc_log_t log = {.log_event = 1, .qlog_importance = EVENT_IMPORTANCE_EXTRA,
                     .log_callbacks = &callbacks, .user_data = line};
    xqc_connection_t conn = {.log = &log};
    xqc_bbr_t bbr = {.congestion_window = 100};
    xqc_cong_ctrl_callback_t cc = xqc_bbr_cb;
    xqc_path_ctx_t path = {.path_id = 3};
    xqc_send_ctl_t ctl = {.ctl_conn = &conn, .ctl_path = &path,
        .ctl_cong_callback = &cc, .ctl_cong = &bbr};
    xqc_packet_out_t po = {.po_frame_types = XQC_FRAME_BIT_STREAM, .po_used_size = 200};

    CU_ASSERT_FALSE(xqc_send_packet_cwnd_allows(&ctl, &po, 0, 0));
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|new_state:cwnd_blocked|path_id:3|"));
    line[0] = 0;
    for (unsigned i = 0; i < 100; i++) {
        CU_ASSERT_FALSE(xqc_send_packet_check_cc(&ctl, &po, 0, i + 1));
    }
    CU_ASSERT_EQUAL(line[0], 0);
    po.po_frame_types = XQC_FRAME_BIT_ACK;
    CU_ASSERT_TRUE(xqc_send_packet_check_cc(&ctl, &po, 0, 102));
    CU_ASSERT_EQUAL(line[0], 0);
    po.po_frame_types = XQC_FRAME_BIT_STREAM;
    bbr.congestion_window = 500;
    ctl.ctl_pacing.pacing_on = 1;
    ctl.ctl_pacing.ctl_ctx = &ctl;
    ctl.path_timer_manager.timer[XQC_TIMER_PACING].timer_is_set = 1;
    CU_ASSERT_FALSE(xqc_send_packet_check_cc(&ctl, &po, 0, 103));
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|new_state:pacing_blocked|path_id:3|"));
    ctl.ctl_pacing.pacing_on = 0;
    CU_ASSERT_TRUE(xqc_send_packet_check_cc(&ctl, &po, 0, 104));
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|new_state:send_unblocked|path_id:3|"));
    CU_ASSERT_FALSE(xqc_send_packet_check_cc(&ctl, &po, 400, 105));
    xqc_send_ctl_destroy(&ctl);
    CU_ASSERT_PTR_NOT_NULL(strstr(line, "|new_state:send_wait_reset|"));
    log.log_event = 0;
    line[0] = 0;
    CU_ASSERT_FALSE(xqc_send_packet_check_cc(&ctl, &po, 400, 106));
    CU_ASSERT_EQUAL(line[0], 0);
#endif
}

void
xqc_test_pool_allocation_alignment(void)
{
    xqc_memory_pool_t *pool = xqc_create_pool(4096);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pool);
    size_t sizes[] = {1, 15, 16, pool->max - 1, pool->max,
                      pool->max + 1, sizeof(xqc_connection_t), 65537};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        unsigned char *data = xqc_pcalloc(pool, sizes[i]);
        CU_ASSERT_PTR_NOT_NULL_FATAL(data);
        CU_ASSERT_EQUAL((uintptr_t) data % XQC_ALIGNMENT, 0);
        for (size_t j = 0; j < sizes[i]; j++) {
            CU_ASSERT_EQUAL(data[j], 0);
        }
        memset(data, 0xa5, sizes[i]);
        CU_ASSERT_EQUAL(data[sizes[i] - 1], 0xa5);
    }
    xqc_destroy_pool(pool);
}

void
xqc_test_pool_allocation_overflow(void)
{
    xqc_memory_pool_t *pool = xqc_create_pool(4096);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pool);
    CU_ASSERT_PTR_NULL(xqc_palloc(pool, SIZE_MAX));
    CU_ASSERT_PTR_NULL(xqc_pcalloc(pool, SIZE_MAX - 1));
    CU_ASSERT_PTR_NULL(pool->large);
    unsigned char *data = xqc_palloc(pool, pool->max);
    CU_ASSERT_PTR_NOT_NULL_FATAL(data);
    CU_ASSERT_EQUAL((uintptr_t) data % XQC_ALIGNMENT, 0);
    memset(data, 0x5a, pool->max);
    xqc_destroy_pool(pool);
}


typedef struct person_s {
    int age;
    char name[20];
    xqc_queue_t queue;
} person_t;

typedef struct xqc_item_s {
    xqc_object_id_t object_id;
    xqc_list_head_t list;
    int data;
} xqc_item_t;

static inline void
test_object_manager_cb(xqc_object_t *o)
{
    /*xqc_item_t* item = (xqc_item_t*)o;
    printf("id:%u, data:%d\n", item->object_id, item->data);*/
}

int
test_object_manager()
{
    xqc_object_manager_t *manager = xqc_object_manager_create(sizeof(xqc_item_t), 4, xqc_default_allocator);
    if (manager == NULL) {
        return 1;
    }

    xqc_item_t *item1 = (xqc_item_t*)xqc_object_manager_alloc(manager);
    if (item1) {
        item1->data = 1;
    }

    xqc_item_t *item2 = (xqc_item_t*)xqc_object_manager_alloc(manager);
    if (item2) {
        item2->data = 2;
        xqc_object_manager_free(manager, item2->object_id);
    }

    xqc_item_t *item3 = (xqc_item_t*)xqc_object_manager_alloc(manager);
    if (item3) {
        item3->data = 3;
    }

    xqc_object_manager_foreach(manager, test_object_manager_cb);

    CU_ASSERT(xqc_object_manager_used_count(manager) == 2);
    CU_ASSERT(xqc_object_manager_free_count(manager) == 2);

    xqc_object_manager_destroy(manager);

    return 0;
}

static inline void
rbtree_cb(xqc_rbtree_node_t* node)
{
    //printf("key=%lu\n", (unsigned long)node->key);
}

int
test_rbtree()
{
    xqc_rbtree_t rbtree;
    xqc_rbtree_init(&rbtree);

    xqc_rbtree_node_t list[] = {
        { 0, 0, 0, 5, xqc_rbtree_black },
        { 0, 0, 0, 1, xqc_rbtree_black },
        { 0, 0, 0, 4, xqc_rbtree_black },
        { 0, 0, 0, 7, xqc_rbtree_black },
        { 0, 0, 0, 8, xqc_rbtree_black },
        { 0, 0, 0, 9, xqc_rbtree_black },
        { 0, 0, 0, 2, xqc_rbtree_black },
        { 0, 0, 0, 0, xqc_rbtree_black },
        { 0, 0, 0, 3, xqc_rbtree_black },
        { 0, 0, 0, 6, xqc_rbtree_black },
    };

    for (size_t i = 0; i < sizeof(list)/sizeof(*list); ++i) {
        xqc_rbtree_insert(&rbtree, &list[i]);
    }

    xqc_rbtree_insert(&rbtree, &list[1]);

    xqc_rbtree_node_t* p = xqc_rbtree_find(&rbtree, 6);
    if (p) {
        //printf("found 6\n");
    }

    p = xqc_rbtree_find(&rbtree, 16);
    if (!p) {
        //printf("not found 16\n");
    }

    xqc_rbtree_delete(&rbtree, 7);
    xqc_rbtree_delete(&rbtree, 1);
    xqc_rbtree_delete(&rbtree, 9);

    CU_ASSERT(xqc_rbtree_count(&rbtree) == 7);

    xqc_rbtree_foreach(&rbtree, rbtree_cb);
    return 0;
}

void
xqc_test_common()
{
    /* test queue */
    xqc_queue_t q;
    xqc_queue_init(&q);
    person_t p1 = { 1, "a1", xqc_queue_initialize(p1.queue) };
    person_t p2 = { 2, "z2", xqc_queue_initialize(p2.queue) };
    person_t p3 = { 3, "s3", xqc_queue_initialize(p3.queue) };
    person_t p4 = { 4, "f4", xqc_queue_initialize(p4.queue) };

    xqc_queue_insert_head(&q, &p1.queue);
    xqc_queue_insert_tail(&q, &p2.queue);
    xqc_queue_insert_head(&q, &p3.queue);
    xqc_queue_insert_tail(&q, &p4.queue);
    xqc_queue_remove(&p3.queue);

    int a[4] = {1,2,4};
    int i = 0;

    xqc_queue_t *pos;
    xqc_queue_foreach(pos, &q) {
        person_t* p = xqc_queue_data(pos, person_t, queue);
        CU_ASSERT(p->age == a[i]);
        ++i;
    }

    /* test hash functions */
    xqc_md5_t ctx;
    xqc_md5_init(&ctx);
    unsigned char buf[] = "hello,world";
    xqc_md5_update(&ctx, buf, 11);

    unsigned char final[16] = {};
    xqc_md5_final(final, &ctx);

    uint32_t hash_value = xqc_murmur_hash2(buf, 11);

    test_object_manager();

    test_rbtree();

    /* test fifo */
    xqc_fifo_t fifo;
    memset(&fifo, 0, sizeof(fifo));
    xqc_fifo_init(&fifo, xqc_default_allocator, sizeof(int), 4);

    xqc_fifo_push_int(&fifo, 3);
    xqc_fifo_push_int(&fifo, 1);
    xqc_fifo_push_int(&fifo, 2);
    xqc_fifo_push_int(&fifo, 4);

    xqc_fifo_pop(&fifo);
    xqc_fifo_pop(&fifo);
    xqc_fifo_push_int(&fifo, 9);
    xqc_fifo_push_int(&fifo, 7);
    xqc_fifo_pop(&fifo);
    xqc_fifo_push_int(&fifo, 5);

    CU_ASSERT(xqc_fifo_length(&fifo) == 4);

    while (xqc_fifo_empty(&fifo) != XQC_TRUE) {
        int i = xqc_fifo_top_int(&fifo);
        //printf("%d, length:%d\n", i, xqc_fifo_length(&fifo));
        xqc_fifo_pop(&fifo);
    }

    xqc_fifo_release(&fifo);
}


#define def_engine_ssl_config   \
xqc_engine_ssl_config_t  engine_ssl_config;             \
engine_ssl_config.private_key_file = "./server.key";    \
engine_ssl_config.cert_file = "./server.crt";           \
engine_ssl_config.ciphers = XQC_TLS_CIPHERS;            \
engine_ssl_config.groups = XQC_TLS_GROUPS;              \
engine_ssl_config.session_ticket_key_len = 0;           \
engine_ssl_config.session_ticket_key_data = NULL;

static ssize_t
null_socket_write(const unsigned char *buf, size_t size,
    const struct sockaddr *peer_addr,
    socklen_t peer_addrlen, void *conn_user_data)
{
    return size;
}

static ssize_t
null_socket_write_ex(uint64_t path_id,
    const unsigned char *buf, size_t size,
    const struct sockaddr *peer_addr,
    socklen_t peer_addrlen, void *conn_user_data)
{
    return size;
}

static void
null_set_event_timer(xqc_msec_t wake_after, void *engine_user_data)
{
    return;
}

void
xqc_write_log_default(xqc_log_level_t lvl, const void *buf, size_t count, void *user_data)
{
    return;
}

const xqc_log_callbacks_t xqc_null_log_cb = {
    .xqc_log_write_err = xqc_write_log_default,
};

xqc_engine_t *
test_create_engine()
{
    def_engine_ssl_config;
    xqc_engine_callback_t callback = {
        .log_callbacks = xqc_null_log_cb,
        .set_event_timer = null_set_event_timer,
    };
    xqc_transport_callbacks_t tcbs = {
        .write_socket = null_socket_write,
        .write_socket_ex = null_socket_write_ex,
    };

    xqc_conn_settings_t conn_settings;
    xqc_engine_t *engine = xqc_engine_create(XQC_ENGINE_CLIENT, NULL, &engine_ssl_config,
                                             &callback, &tcbs, NULL);

    xqc_h3_callbacks_t h3_cbs = {
        .h3c_cbs = {
            .h3_conn_create_notify = NULL,
            .h3_conn_close_notify = NULL,
            .h3_conn_handshake_finished = NULL,
        },
        .h3r_cbs = {
            .h3_request_create_notify = NULL,
            .h3_request_close_notify = NULL,
            .h3_request_read_notify = NULL,
            .h3_request_write_notify = NULL,
        }
    };

    /* init http3 context */
    int ret = xqc_h3_ctx_init(engine, &h3_cbs);
    if (ret != XQC_OK) {
        xqc_engine_destroy(engine);
        return NULL;
    }

    /* transport ALPN */
    xqc_app_proto_callbacks_t transport_cbs = {{NULL}, {NULL}};
    xqc_engine_register_alpn(engine, "transport", 9, &transport_cbs, NULL);

    return engine;
}

xqc_engine_t *
test_create_engine_server()
{
    def_engine_ssl_config;
    xqc_engine_callback_t callback = {
        .log_callbacks = xqc_null_log_cb,
        .set_event_timer = null_set_event_timer,
    };
    xqc_transport_callbacks_t tcbs = {
        .write_socket = null_socket_write,
    };

    xqc_conn_settings_t conn_settings;
    xqc_engine_t *engine = xqc_engine_create(XQC_ENGINE_SERVER, NULL, &engine_ssl_config,
                                             &callback, &tcbs, NULL);

    xqc_h3_callbacks_t h3_cbs = {
        .h3c_cbs = {
            .h3_conn_create_notify = NULL,
            .h3_conn_close_notify = NULL,
            .h3_conn_handshake_finished = NULL,
        },
        .h3r_cbs = {
            .h3_request_create_notify = NULL,
            .h3_request_close_notify = NULL,
            .h3_request_read_notify = NULL,
            .h3_request_write_notify = NULL,
        }
    };

    /* init http3 context */
    int ret = xqc_h3_ctx_init(engine, &h3_cbs);
    if (ret != XQC_OK) {
        xqc_engine_destroy(engine);
        return NULL;
    }

    /* transport ALPN */
    xqc_app_proto_callbacks_t transport_cbs = {{NULL}, {NULL}};
    xqc_engine_register_alpn(engine, "transport", 9, &transport_cbs, NULL);

    return engine;
}

const xqc_cid_t *
test_cid_connect(xqc_engine_t *engine)
{
    xqc_conn_settings_t conn_settings;
    memset(&conn_settings, 0, sizeof(xqc_conn_settings_t));
    conn_settings.proto_version = XQC_VERSION_V1;
    
    xqc_conn_ssl_config_t conn_ssl_config;
    memset(&conn_ssl_config, 0, sizeof(conn_ssl_config));
    const xqc_cid_t *cid = xqc_connect(engine, &conn_settings, NULL, 0, "", 0, &conn_ssl_config,
                                       NULL, 0, "transport", NULL);
    return cid;
}

static xqc_connection_t *
test_connect(xqc_engine_t *engine)
{
    const xqc_cid_t *cid = test_cid_connect(engine);
    if (cid == NULL) {
        return NULL;
    }
    return xqc_engine_conns_hash_find(engine, cid, 's');
}

xqc_connection_t *
test_engine_connect()
{
    xqc_engine_t *engine = test_create_engine();
    if (engine == NULL) {
        return NULL;
    }
    xqc_connection_t *conn = test_connect(engine);
    return conn;
}

