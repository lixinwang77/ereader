#pragma once

/*
 * Captive portal helpers for the 传书 SoftAP (no ESP-IDF dependencies, so the host
 * tests in test_host/ build them as they are).
 *
 * - captive_dns_reply(): the tiny DNS server's answer. Every A query gets the
 *   SoftAP address, so phones send their "am I online?" probes to the reader.
 * - captive_classify(): which system probe (if any) an HTTP request is, from its
 *   Host header and path. transfer.c answers Apple and Android probes with a
 *   redirect to /portal (the page the system's sign-in window shows) until the
 *   phone was released, and everything else on a foreign host with a redirect
 *   to the 传书 page.
 * - captive_clients_*: the phones (by IPv4) that pressed "去浏览器传书" on the
 *   portal page. Their probes are answered as "online", so iOS shows 完成 and
 *   keeps the Wi-Fi, and the phone's own browser can reach the page.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Seconds a hijacked DNS answer may be cached. Short: phones flush on network
 * change anyway, and nothing keeps the fake answer once the reader's AP is gone. */
#define CAPTIVE_DNS_TTL_S 60
/* Biggest DNS message the server reads or writes (plain UDP, no EDNS answers). */
#define CAPTIVE_DNS_MAX 512

/**
 * Build the reply to one DNS query.
 *
 * - One question, class IN, type A or ANY: one A record with @p ipv4 (network order
 *   bytes, e.g. {192,168,7,1}).
 * - Any other type (AAAA, HTTPS, ...): NOERROR with no answer, so the client falls
 *   back to IPv4 at once instead of waiting.
 * - Opcode other than QUERY: NOTIMP. Malformed question or qdcount != 1: FORMERR.
 * - A message that is itself a response, or shorter than a DNS header: no reply.
 *
 * Additional records in the query (EDNS OPT) are ignored and not echoed.
 *
 * @return length of the reply written to @p out, or 0 to send nothing.
 */
size_t captive_dns_reply(const uint8_t *query, size_t query_len, uint8_t *out, size_t out_cap,
                         const uint8_t ipv4[4]);

typedef enum {
    CAPTIVE_OURS = 0,      /* Host is the reader itself (or missing): serve normally */
    CAPTIVE_PROBE_APPLE,   /* iOS / iPadOS / macOS: captive.apple.com and friends */
    CAPTIVE_PROBE_ANDROID, /* /generate_204 or /gen_204 on any host (Google and OEMs) */
    CAPTIVE_PROBE_WINDOWS, /* msftconnecttest.com / msftncsi.com */
    CAPTIVE_PROBE_FIREFOX, /* detectportal.firefox.com */
    CAPTIVE_OTHER_HOST,    /* any other name a phone or browser looked up */
} captive_kind_t;

/**
 * Classify a request by its Host header (port allowed, case ignored; NULL or "" =
 * ours) and its URI (query string allowed). @p own_host is the reader's address,
 * e.g. "192.168.7.1".
 */
captive_kind_t captive_classify(const char *host, const char *uri, const char *own_host);

#define CAPTIVE_MAX_CLIENTS 8 /* SoftAP allows 4 stations; leases can move */

typedef struct {
    uint32_t ip[CAPTIVE_MAX_CLIENTS]; /* IPv4 in the byte order the caller uses; 0 = free */
    unsigned next;                    /* slot reused when full (oldest first) */
} captive_clients_t;

void captive_clients_clear(captive_clients_t *c);
void captive_clients_add(captive_clients_t *c, uint32_t ip);
bool captive_clients_has(const captive_clients_t *c, uint32_t ip);

#ifdef __cplusplus
}
#endif
