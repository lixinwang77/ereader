/*
 * Captive portal helpers: DNS answers, probe classification, released phones.
 * Pure C (no ESP-IDF), tested on the host by test_host/test_captive.c.
 */
#include "captive.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

/* ---- DNS ---- */

#define DNS_HDR_LEN 12
#define DNS_FLAG_QR 0x8000u
#define DNS_FLAG_AA 0x0400u
#define DNS_FLAG_RD 0x0100u
#define DNS_FLAG_RA 0x0080u
#define DNS_RCODE_FORMERR 1u
#define DNS_RCODE_NOTIMP 4u
#define DNS_TYPE_A 1u
#define DNS_TYPE_ANY 255u
#define DNS_CLASS_IN 1u

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* Header-only reply with an error code: same id and opcode, no records. */
static size_t dns_error(const uint8_t *query, uint8_t *out, size_t out_cap, unsigned rcode)
{
    if (out_cap < DNS_HDR_LEN) {
        return 0;
    }
    uint16_t qflags = rd16(query + 2);
    uint16_t flags = (uint16_t)(DNS_FLAG_QR | (qflags & 0x7800u) /* opcode */ |
                                (qflags & DNS_FLAG_RD) | DNS_FLAG_RA | (rcode & 0xFu));
    memcpy(out, query, 2); /* id */
    wr16(out + 2, flags);
    memset(out + 4, 0, DNS_HDR_LEN - 4);
    return DNS_HDR_LEN;
}

size_t captive_dns_reply(const uint8_t *query, size_t query_len, uint8_t *out, size_t out_cap,
                         const uint8_t ipv4[4])
{
    if (!query || !out || !ipv4 || query_len < DNS_HDR_LEN) {
        return 0;
    }
    uint16_t qflags = rd16(query + 2);
    if (qflags & DNS_FLAG_QR) {
        return 0; /* a response, not a question: never answer (no loops) */
    }
    if (((qflags >> 11) & 0xFu) != 0) {
        return dns_error(query, out, out_cap, DNS_RCODE_NOTIMP);
    }
    if (rd16(query + 4) != 1) {
        return dns_error(query, out, out_cap, DNS_RCODE_FORMERR);
    }

    /* QNAME: plain labels ending in a zero byte; no compression in a question. */
    size_t pos = DNS_HDR_LEN;
    size_t name_len = 0;
    for (;;) {
        if (pos >= query_len) {
            return dns_error(query, out, out_cap, DNS_RCODE_FORMERR);
        }
        uint8_t l = query[pos];
        if (l == 0) {
            pos++;
            name_len++;
            break;
        }
        if (l > 63) { /* 0xC0 pointer or reserved label type */
            return dns_error(query, out, out_cap, DNS_RCODE_FORMERR);
        }
        name_len += (size_t)l + 1;
        if (name_len > 255) {
            return dns_error(query, out, out_cap, DNS_RCODE_FORMERR);
        }
        pos += (size_t)l + 1;
    }
    if (pos + 4 > query_len) {
        return dns_error(query, out, out_cap, DNS_RCODE_FORMERR);
    }
    uint16_t qtype = rd16(query + pos);
    uint16_t qclass = rd16(query + pos + 2);
    pos += 4;
    const size_t question_len = pos - DNS_HDR_LEN;
    const bool answer_a = (qclass == DNS_CLASS_IN) && (qtype == DNS_TYPE_A || qtype == DNS_TYPE_ANY);

    const size_t answer_len = answer_a ? 16 : 0; /* ptr(2) type(2) class(2) ttl(4) len(2) ip(4) */
    const size_t total = DNS_HDR_LEN + question_len + answer_len;
    if (total > out_cap) {
        return 0;
    }

    memcpy(out, query, 2);
    wr16(out + 2, (uint16_t)(DNS_FLAG_QR | DNS_FLAG_AA | (qflags & DNS_FLAG_RD) | DNS_FLAG_RA));
    wr16(out + 4, 1);
    wr16(out + 6, answer_a ? 1 : 0);
    wr16(out + 8, 0);
    wr16(out + 10, 0);
    memcpy(out + DNS_HDR_LEN, query + DNS_HDR_LEN, question_len);
    if (answer_a) {
        uint8_t *a = out + DNS_HDR_LEN + question_len;
        wr16(a, 0xC000u | DNS_HDR_LEN); /* name: pointer to the question */
        wr16(a + 2, DNS_TYPE_A);
        wr16(a + 4, DNS_CLASS_IN);
        a[6] = (uint8_t)(CAPTIVE_DNS_TTL_S >> 24);
        a[7] = (uint8_t)(CAPTIVE_DNS_TTL_S >> 16);
        a[8] = (uint8_t)(CAPTIVE_DNS_TTL_S >> 8);
        a[9] = (uint8_t)CAPTIVE_DNS_TTL_S;
        wr16(a + 10, 4);
        memcpy(a + 12, ipv4, 4);
    }
    return total;
}

/* ---- HTTP probe classification ---- */

/* Host without port, lower case, without a trailing dot. False if it does not fit. */
static bool host_norm(const char *host, char *out, size_t cap)
{
    size_t n = 0;
    if (host[0] == '[') { /* IPv6 literal: keep as is up to ']' */
        const char *end = strchr(host, ']');
        if (!end) {
            return false;
        }
        n = (size_t)(end - host) + 1;
    } else {
        const char *colon = strchr(host, ':');
        n = colon ? (size_t)(colon - host) : strlen(host);
    }
    if (n >= cap) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        out[i] = (char)tolower((unsigned char)host[i]);
    }
    if (n > 0 && out[n - 1] == '.') {
        n--;
    }
    out[n] = '\0';
    return true;
}

/* host == domain, or host ends with "." + domain. */
static bool host_is(const char *host, const char *domain)
{
    size_t hl = strlen(host);
    size_t dl = strlen(domain);
    if (hl == dl) {
        return strcmp(host, domain) == 0;
    }
    return hl > dl && host[hl - dl - 1] == '.' && strcmp(host + hl - dl, domain) == 0;
}

/* Path part of the URI (before '?' or '#') equals @p want, case ignored. */
static bool path_is(const char *uri, const char *want)
{
    size_t n = strcspn(uri, "?#");
    return n == strlen(want) && strncasecmp(uri, want, n) == 0;
}

captive_kind_t captive_classify(const char *host, const char *uri, const char *own_host)
{
    if (!host || !host[0]) {
        return CAPTIVE_OURS; /* HTTP/1.0 without Host: only reachable by address */
    }
    char h[128];
    if (!host_norm(host, h, sizeof(h))) {
        return CAPTIVE_OTHER_HOST;
    }
    if (own_host && strcmp(h, own_host) == 0) {
        return CAPTIVE_OURS;
    }
    if (!uri) {
        uri = "/";
    }

    /* Apple: captive.apple.com/hotspot-detect.html (iOS 7+, macOS), plus the older
     * www.apple.com/library/test/success.html and the alternate domains iOS rotates. */
    static const char *const apple[] = {
        "apple.com", "appleiphonecell.com", "ibook.info", "itools.info",
        "airport.us", "thinkdifferent.us",
    };
    for (size_t i = 0; i < sizeof(apple) / sizeof(apple[0]); i++) {
        if (host_is(h, apple[i])) {
            return CAPTIVE_PROBE_APPLE;
        }
    }
    /* Android and the Chinese ROMs (MIUI connect.rom.miui.com, Huawei
     * connectivitycheck.platform.hicloud.com, vivo, OPPO ...) all ask for a 204. */
    if (path_is(uri, "/generate_204") || path_is(uri, "/gen_204")) {
        return CAPTIVE_PROBE_ANDROID;
    }
    if (host_is(h, "msftconnecttest.com") || host_is(h, "msftncsi.com")) {
        return CAPTIVE_PROBE_WINDOWS;
    }
    if (host_is(h, "detectportal.firefox.com")) {
        return CAPTIVE_PROBE_FIREFOX;
    }
    return CAPTIVE_OTHER_HOST;
}

/* ---- Released phones ---- */

void captive_clients_clear(captive_clients_t *c)
{
    memset(c, 0, sizeof(*c));
}

void captive_clients_add(captive_clients_t *c, uint32_t ip)
{
    if (ip == 0 || captive_clients_has(c, ip)) {
        return;
    }
    for (unsigned i = 0; i < CAPTIVE_MAX_CLIENTS; i++) {
        if (c->ip[i] == 0) {
            c->ip[i] = ip;
            return;
        }
    }
    c->ip[c->next] = ip;
    c->next = (c->next + 1) % CAPTIVE_MAX_CLIENTS;
}

bool captive_clients_has(const captive_clients_t *c, uint32_t ip)
{
    if (ip == 0) {
        return false;
    }
    for (unsigned i = 0; i < CAPTIVE_MAX_CLIENTS; i++) {
        if (c->ip[i] == ip) {
            return true;
        }
    }
    return false;
}
