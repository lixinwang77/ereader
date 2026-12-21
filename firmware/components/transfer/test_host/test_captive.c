/*
 * Host unit tests for the captive portal helpers (components/transfer/captive.c):
 * DNS replies, system probe classification and the list of released phones.
 *
 *   make -C firmware/components/transfer/test_host
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "captive.h"

static int g_checks, g_failed;
static const char *g_test;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] CHECK(%s) failed\n", __FILE__, __LINE__, g_test, #cond);   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        long long _a = (long long)(a), _b = (long long)(b);                                        \
        g_checks++;                                                                                \
        if (_a != _b) {                                                                            \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] %s == %lld, expected %lld\n", __FILE__, __LINE__, g_test,  \
                    #a, _a, _b);                                                                   \
        }                                                                                          \
    } while (0)

static const uint8_t k_ip[4] = {192, 168, 7, 1};
#define OWN "192.168.7.1"

static unsigned rd16(const uint8_t *p)
{
    return (unsigned)((p[0] << 8) | p[1]);
}

/* Builds a query: header + name ("a.b.c" -> labels) + type/class, plus an optional
 * EDNS OPT record like iOS and Android send. Returns its length. */
static size_t make_query(uint8_t *buf, uint16_t id, uint16_t flags, uint16_t qdcount,
                         const char *name, uint16_t qtype, uint16_t qclass, int with_opt)
{
    size_t p = 0;
    buf[p++] = (uint8_t)(id >> 8);
    buf[p++] = (uint8_t)id;
    buf[p++] = (uint8_t)(flags >> 8);
    buf[p++] = (uint8_t)flags;
    buf[p++] = (uint8_t)(qdcount >> 8);
    buf[p++] = (uint8_t)qdcount;
    buf[p++] = 0;
    buf[p++] = 0; /* an */
    buf[p++] = 0;
    buf[p++] = 0; /* ns */
    buf[p++] = 0;
    buf[p++] = with_opt ? 1 : 0; /* ar */
    const char *s = name;
    while (*s) {
        const char *dot = strchr(s, '.');
        size_t l = dot ? (size_t)(dot - s) : strlen(s);
        buf[p++] = (uint8_t)l;
        memcpy(buf + p, s, l);
        p += l;
        s += l;
        if (*s == '.') {
            s++;
        }
    }
    buf[p++] = 0;
    buf[p++] = (uint8_t)(qtype >> 8);
    buf[p++] = (uint8_t)qtype;
    buf[p++] = (uint8_t)(qclass >> 8);
    buf[p++] = (uint8_t)qclass;
    if (with_opt) {
        static const uint8_t opt[] = {0, 0, 41, 0x10, 0, 0, 0, 0, 0, 0, 0};
        memcpy(buf + p, opt, sizeof(opt));
        p += sizeof(opt);
    }
    return p;
}

static void test_dns_a(void)
{
    g_test = "dns_a";
    uint8_t q[CAPTIVE_DNS_MAX], r[CAPTIVE_DNS_MAX];
    size_t ql = make_query(q, 0xBEEF, 0x0100 /* RD */, 1, "captive.apple.com", 1, 1, 0);
    size_t rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, ql + 16);
    CHECK_EQ(rd16(r), 0xBEEF);
    CHECK_EQ(rd16(r + 2), 0x8580); /* QR AA RD RA, NOERROR */
    CHECK_EQ(rd16(r + 4), 1);
    CHECK_EQ(rd16(r + 6), 1);
    CHECK_EQ(rd16(r + 8), 0);
    CHECK_EQ(rd16(r + 10), 0);
    CHECK(memcmp(r + 12, q + 12, ql - 12) == 0); /* question echoed */
    const uint8_t *a = r + ql;
    CHECK_EQ(rd16(a), 0xC00C);
    CHECK_EQ(rd16(a + 2), 1);
    CHECK_EQ(rd16(a + 4), 1);
    CHECK_EQ(((unsigned)a[6] << 24) | ((unsigned)a[7] << 16) | ((unsigned)a[8] << 8) | a[9],
             CAPTIVE_DNS_TTL_S);
    CHECK_EQ(rd16(a + 10), 4);
    CHECK(memcmp(a + 12, k_ip, 4) == 0);

    /* RD clear stays clear. */
    ql = make_query(q, 1, 0, 1, "connectivitycheck.gstatic.com", 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, ql + 16);
    CHECK_EQ(rd16(r + 2), 0x8480);

    /* ANY gets the A record too; the root name works. */
    ql = make_query(q, 2, 0x0100, 1, "", 255, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, ql + 16);
    CHECK_EQ(rd16(r + 6), 1);
}

static void test_dns_edns_dropped(void)
{
    g_test = "dns_edns";
    uint8_t q[CAPTIVE_DNS_MAX], r[CAPTIVE_DNS_MAX];
    size_t ql = make_query(q, 7, 0x0100, 1, "www.msftconnecttest.com", 1, 1, 1);
    size_t rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    size_t question_end = ql - 11; /* minus the OPT record */
    CHECK_EQ(rl, question_end + 16);
    CHECK_EQ(rd16(r + 10), 0); /* no additional records echoed */
    CHECK(memcmp(r + 12, q + 12, question_end - 12) == 0);
    CHECK(memcmp(r + question_end + 12, k_ip, 4) == 0);
}

static void test_dns_nodata(void)
{
    g_test = "dns_nodata";
    uint8_t q[CAPTIVE_DNS_MAX], r[CAPTIVE_DNS_MAX];
    /* AAAA, HTTPS (65) and class CH: NOERROR, question only. */
    const uint16_t types[][2] = {{28, 1}, {65, 1}, {1, 3}, {16, 1}};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        size_t ql = make_query(q, 9, 0x0100, 1, "www.apple.com", types[i][0], types[i][1], 1);
        size_t rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
        CHECK_EQ(rl, ql - 11);
        CHECK_EQ(rd16(r + 2), 0x8580);
        CHECK_EQ(rd16(r + 4), 1);
        CHECK_EQ(rd16(r + 6), 0);
        CHECK_EQ(rd16(r + 10), 0);
    }
}

static void test_dns_errors(void)
{
    g_test = "dns_errors";
    uint8_t q[CAPTIVE_DNS_MAX], r[CAPTIVE_DNS_MAX];
    size_t ql, rl;

    /* Too short, NULLs: nothing. */
    memset(q, 0, sizeof(q));
    CHECK_EQ(captive_dns_reply(q, 11, r, sizeof(r), k_ip), 0);
    CHECK_EQ(captive_dns_reply(NULL, 40, r, sizeof(r), k_ip), 0);
    CHECK_EQ(captive_dns_reply(q, 40, NULL, sizeof(r), k_ip), 0);

    /* A response (QR set) is never answered. */
    ql = make_query(q, 3, 0x8180, 1, "a.b", 1, 1, 0);
    CHECK_EQ(captive_dns_reply(q, ql, r, sizeof(r), k_ip), 0);

    /* Opcode STATUS (2): NOTIMP, header only, opcode kept. */
    ql = make_query(q, 4, 0x1100, 1, "a.b", 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r), 4);
    CHECK_EQ(rd16(r + 2), 0x9184);
    CHECK_EQ(rd16(r + 4), 0);

    /* qdcount 0 or 2: FORMERR. */
    ql = make_query(q, 5, 0x0100, 0, "a.b", 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);
    ql = make_query(q, 5, 0x0100, 2, "a.b", 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);

    /* Compression pointer in the question: FORMERR. */
    ql = make_query(q, 6, 0x0100, 1, "a", 1, 1, 0);
    q[12] = 0xC0;
    q[13] = 0x0C;
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);

    /* Name runs off the end; type/class missing. */
    ql = make_query(q, 6, 0x0100, 1, "example.com", 1, 1, 0);
    rl = captive_dns_reply(q, 16, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);
    rl = captive_dns_reply(q, ql - 2, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);

    /* Label of 64 bytes; name over 255 bytes. */
    char name[400];
    memset(name, 'x', 64);
    name[64] = '\0';
    ql = make_query(q, 8, 0x0100, 1, name, 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);
    size_t n = 0;
    for (int i = 0; i < 5; i++) { /* 5 x (1 + 60) = 305 bytes */
        memset(name + n, 'y', 60);
        n += 60;
        name[n++] = '.';
    }
    name[n - 1] = '\0';
    ql = make_query(q, 8, 0x0100, 1, name, 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, 12);
    CHECK_EQ(rd16(r + 2) & 0xF, 1);

    /* A name of exactly 255 bytes is fine: 4 x 62-byte labels (252) + 1-byte label
     * (2) + root (1). */
    n = 0;
    for (int i = 0; i < 4; i++) {
        memset(name + n, 'z', 62);
        n += 62;
        name[n++] = '.';
    }
    name[n++] = 'q';
    name[n] = '\0';
    ql = make_query(q, 8, 0x0100, 1, name, 1, 1, 0);
    rl = captive_dns_reply(q, ql, r, sizeof(r), k_ip);
    CHECK_EQ(rl, ql + 16);

    /* Output buffer too small: nothing rather than a cut reply. */
    ql = make_query(q, 9, 0x0100, 1, "a.b", 1, 1, 0);
    CHECK_EQ(captive_dns_reply(q, ql, r, ql + 15, k_ip), 0);
    CHECK_EQ(captive_dns_reply(q, ql, r, ql + 16, k_ip), ql + 16);
    CHECK_EQ(captive_dns_reply(q, 11, r, 11, k_ip), 0);
}

/* Random bytes: no crash or overrun (ASan), and any reply is well formed. */
static void test_dns_fuzz(void)
{
    g_test = "dns_fuzz";
    uint8_t q[CAPTIVE_DNS_MAX], r[CAPTIVE_DNS_MAX];
    srand(12345);
    int replies = 0;
    for (int iter = 0; iter < 200000; iter++) {
        size_t ql = (size_t)(rand() % 64);
        uint8_t *qq = malloc(ql ? ql : 1); /* exact size so ASan sees over-reads */
        for (size_t i = 0; i < ql; i++) {
            qq[i] = (uint8_t)rand();
        }
        if (ql > 5 && (iter & 1)) { /* half look like plain queries */
            qq[2] &= 0x07;
            qq[4] = 0;
            qq[5] = 1;
            for (size_t i = 12; i < ql; i++) {
                qq[i] &= 0x3F;
            }
        }
        size_t cap = (size_t)(rand() % 2) ? sizeof(r) : (size_t)(rand() % 40);
        size_t rl = captive_dns_reply(qq, ql, r, cap, k_ip);
        CHECK(rl <= cap);
        if (rl) {
            replies++;
            CHECK(rl >= 12);
            CHECK(memcmp(r, qq, 2) == 0);
            CHECK(r[2] & 0x80);
        }
        free(qq);
        (void)q;
    }
    CHECK(replies > 1000);
}

static void test_classify(void)
{
    g_test = "classify";
    CHECK_EQ(captive_classify(NULL, "/", OWN), CAPTIVE_OURS);
    CHECK_EQ(captive_classify("", "/", OWN), CAPTIVE_OURS);
    CHECK_EQ(captive_classify("192.168.7.1", "/", OWN), CAPTIVE_OURS);
    CHECK_EQ(captive_classify("192.168.7.1:80", "/api/info", OWN), CAPTIVE_OURS);
    CHECK_EQ(captive_classify("192.168.7.1.", "/", OWN), CAPTIVE_OURS);
    /* A probe path on the reader's own address is just a page there. */
    CHECK_EQ(captive_classify("192.168.7.1", "/generate_204", OWN), CAPTIVE_OURS);
    CHECK_EQ(captive_classify("192.168.7.10", "/", OWN), CAPTIVE_OTHER_HOST);

    CHECK_EQ(captive_classify("captive.apple.com", "/hotspot-detect.html", OWN), CAPTIVE_PROBE_APPLE);
    CHECK_EQ(captive_classify("CAPTIVE.APPLE.COM.", "/", OWN), CAPTIVE_PROBE_APPLE);
    CHECK_EQ(captive_classify("captive.apple.com:80", "/abc/def.html", OWN), CAPTIVE_PROBE_APPLE);
    CHECK_EQ(captive_classify("www.apple.com", "/library/test/success.html", OWN),
             CAPTIVE_PROBE_APPLE);
    CHECK_EQ(captive_classify("www.appleiphonecell.com", "/", OWN), CAPTIVE_PROBE_APPLE);
    CHECK_EQ(captive_classify("www.thinkdifferent.us", "/", OWN), CAPTIVE_PROBE_APPLE);
    CHECK_EQ(captive_classify("notapple.com", "/hotspot-detect.html", OWN), CAPTIVE_OTHER_HOST);
    CHECK_EQ(captive_classify("apple.com.example.cn", "/", OWN), CAPTIVE_OTHER_HOST);

    CHECK_EQ(captive_classify("connectivitycheck.gstatic.com", "/generate_204", OWN),
             CAPTIVE_PROBE_ANDROID);
    CHECK_EQ(captive_classify("www.google.com", "/gen_204", OWN), CAPTIVE_PROBE_ANDROID);
    CHECK_EQ(captive_classify("connect.rom.miui.com", "/generate_204?x=1", OWN),
             CAPTIVE_PROBE_ANDROID);
    CHECK_EQ(captive_classify("connectivitycheck.platform.hicloud.com", "/generate_204", OWN),
             CAPTIVE_PROBE_ANDROID);
    CHECK_EQ(captive_classify("wifi.vivo.com.cn", "/generate_204", OWN), CAPTIVE_PROBE_ANDROID);
    CHECK_EQ(captive_classify("www.google.com", "/generate_2045", OWN), CAPTIVE_OTHER_HOST);
    CHECK_EQ(captive_classify("www.google.com", "/x/generate_204", OWN), CAPTIVE_OTHER_HOST);

    CHECK_EQ(captive_classify("www.msftconnecttest.com", "/connecttest.txt", OWN),
             CAPTIVE_PROBE_WINDOWS);
    CHECK_EQ(captive_classify("www.msftconnecttest.com", "/redirect", OWN), CAPTIVE_PROBE_WINDOWS);
    CHECK_EQ(captive_classify("www.msftncsi.com", "/ncsi.txt", OWN), CAPTIVE_PROBE_WINDOWS);
    CHECK_EQ(captive_classify("detectportal.firefox.com", "/canonical.html", OWN),
             CAPTIVE_PROBE_FIREFOX);

    CHECK_EQ(captive_classify("www.baidu.com", "/", OWN), CAPTIVE_OTHER_HOST);
    CHECK_EQ(captive_classify("[fe80::1]:80", "/", OWN), CAPTIVE_OTHER_HOST);
    CHECK_EQ(captive_classify("[fe80::1", "/", OWN), CAPTIVE_OTHER_HOST);
    char longhost[300];
    memset(longhost, 'a', sizeof(longhost) - 1);
    longhost[sizeof(longhost) - 1] = '\0';
    CHECK_EQ(captive_classify(longhost, "/", OWN), CAPTIVE_OTHER_HOST);
    CHECK_EQ(captive_classify("captive.apple.com", NULL, OWN), CAPTIVE_PROBE_APPLE);
}

static void test_clients(void)
{
    g_test = "clients";
    captive_clients_t c;
    captive_clients_clear(&c);
    CHECK(!captive_clients_has(&c, 0));
    CHECK(!captive_clients_has(&c, 5));
    captive_clients_add(&c, 0); /* ignored */
    CHECK(!captive_clients_has(&c, 0));
    captive_clients_add(&c, 5);
    captive_clients_add(&c, 5);
    CHECK(captive_clients_has(&c, 5));
    for (uint32_t ip = 10; ip < 10 + CAPTIVE_MAX_CLIENTS - 1; ip++) {
        captive_clients_add(&c, ip);
    }
    CHECK(captive_clients_has(&c, 5));
    CHECK(captive_clients_has(&c, 10 + CAPTIVE_MAX_CLIENTS - 2));
    captive_clients_add(&c, 99); /* full: replaces the first slot */
    CHECK(captive_clients_has(&c, 99));
    CHECK(!captive_clients_has(&c, 5));
    CHECK(captive_clients_has(&c, 10));
    captive_clients_add(&c, 100); /* then the next */
    CHECK(!captive_clients_has(&c, 10));
    CHECK(captive_clients_has(&c, 99));
    captive_clients_clear(&c);
    CHECK(!captive_clients_has(&c, 99));
    CHECK(!captive_clients_has(&c, 100));
}

int main(void)
{
    test_dns_a();
    test_dns_edns_dropped();
    test_dns_nodata();
    test_dns_errors();
    test_dns_fuzz();
    test_classify();
    test_clients();
    printf("captive: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
