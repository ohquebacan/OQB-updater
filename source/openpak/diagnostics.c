#include "diagnostics.h"
#ifndef OQB_UPDATER
#include "i18n.h"
#endif
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef OPENPAK_HOST_TEST
#include "netfetch.h"
#include <curl/curl.h>
#include <switch.h>
#endif

const char *const diag_labels[DIAG_ROWS] = {"OpenPak hosts files",   "OpenPak certificate",
                                            "NAT server DNS",        "Network profile",
                                            "Sign-in configuration", "UDP server 1",
                                            "UDP server 2",          "External mapping",
                                            "Reboot"};

const char *diag_value(const diagnostics *d, int row) {
    static const char *const cert[] = {"Skipped", "Active", "Not active", "Probe error"};
    static const char *const dns[] = {"Skipped", "Lookup failed", "Same address", "Distinct addresses",
                                      "Blocked address"};
    static const char *const ports[] = {"No reply", "10025 only", "10125 only", "10025 and 10125"};
    if (row == 0)
        return !d->enabled ? "OpenPak inactive" : d->hosts_ok ? "Match" : "Check rules";
    if (row == DIAG_ROWS - 1)
        return d->reboot ? "Required" : "No changes this session";
    if (d->reboot || !d->enabled)
        return "Skipped";
    if (row == 1) {
        unsigned c = (unsigned)d->cert <= CERT_PROBE_ERROR ? (unsigned)d->cert : CERT_PROBE_ERROR;
        return cert[c];
    }
    if (!d->online)
        return "Network unavailable";
    switch (row) {
    case 2:
        return dns[d->dns];
    case 3:
        return d->profile ? "Reached" : "Unavailable";
    case 4:
        return d->auth ? "Reached" : "Unavailable";
    case 5:
    case 6:
        return d->udp_error ? "Probe error" : ports[(d->replies >> (2 * (row - 5))) & 3];
    default:
        return d->changed ? "Varies by destination" : d->replies == 15 ? "Stable in test" : "Inconclusive";
    }
}

const char *diag_advice(const diagnostics *d) {
    if (!d->enabled)
        return "Select OpenPak from the network list and reboot before testing.";
    if (d->reboot)
        return "Reboot before testing again. The console loads host rules at startup.";
    if (!d->hosts_ok)
        return "Check for changed or competing hosts files. Repair the rules and reboot.";
    if (d->cert == CERT_INACTIVE)
        return "Boot OpenPak (package3-openpak) in hekate, or reapply OpenPak and reboot.";
    if (d->cert != CERT_ACTIVE)
        return "Could not verify the OpenPak certificate. Reapply OpenPak and reboot.";
    if (!d->online)
        return "Connect to the internet and retry.";
    if (d->dns != DNS_DISTINCT)
        return "Check DNS filters and competing network tools, then reboot and retry.";
    if (!d->profile || !d->auth)
        return "Check status.openpak.org and retry on another network.";
    if (d->udp_error)
        return "Could not run the UDP test. Reconnect and retry.";
    if (d->replies != 15)
        return "Missing UDP replies. Check service status and compare another network.";
    if (d->changed)
        return "NAT may restrict peer connections. Compare another network or ask your ISP.";
    return "Checks passed. If joining fails, verify your account link and try another network.";
}

#ifndef OQB_UPDATER  // OQB Updater pone sus propios textos
const char *diag_label_ui(int row) {
    static const openpak_str_id ids[DIAG_ROWS] = {
        STR_DIAG_ROW_HOSTS, STR_DIAG_ROW_CERT, STR_DIAG_ROW_DNS,
        STR_DIAG_ROW_PROFILE, STR_DIAG_ROW_AUTH, STR_DIAG_ROW_UDP1,
        STR_DIAG_ROW_UDP2, STR_DIAG_ROW_MAPPING, STR_DIAG_ROW_REBOOT,
    };
    return (unsigned)row < DIAG_ROWS ? openpak_tr(ids[row]) : "";
}

const char *diag_value_ui(const diagnostics *d, int row) {
    static const openpak_str_id cert[] = {
        STR_DIAG_VAL_SKIPPED, STR_DIAG_VAL_ACTIVE, STR_DIAG_VAL_NOT_ACTIVE, STR_DIAG_VAL_PROBE_ERROR,
    };
    static const openpak_str_id dns[] = {
        STR_DIAG_VAL_SKIPPED, STR_DIAG_VAL_DNS_FAILED, STR_DIAG_VAL_DNS_SAME,
        STR_DIAG_VAL_DNS_DISTINCT, STR_DIAG_VAL_DNS_BLOCKED,
    };
    static const openpak_str_id ports[] = {
        STR_DIAG_VAL_NO_REPLY, STR_DIAG_VAL_10025_ONLY, STR_DIAG_VAL_10125_ONLY, STR_DIAG_VAL_BOTH_PORTS,
    };
    if (row == 0)
        return openpak_tr(!d->enabled ? STR_DIAG_VAL_INACTIVE
                          : d->hosts_ok ? STR_DIAG_VAL_MATCH : STR_DIAG_VAL_CHECK_RULES);
    if (row == DIAG_ROWS - 1)
        return openpak_tr(d->reboot ? STR_DIAG_VAL_REQUIRED : STR_DIAG_VAL_NO_CHANGES);
    if (d->reboot || !d->enabled)
        return openpak_tr(STR_DIAG_VAL_SKIPPED);
    if (row == 1) {
        unsigned c = (unsigned)d->cert <= CERT_PROBE_ERROR ? (unsigned)d->cert : CERT_PROBE_ERROR;
        return openpak_tr(cert[c]);
    }
    if (!d->online)
        return openpak_tr(STR_DIAG_VAL_NET_UNAVAIL);
    switch (row) {
    case 2:
        return openpak_tr(dns[d->dns]);
    case 3:
        return openpak_tr(d->profile ? STR_DIAG_VAL_REACHED : STR_DIAG_VAL_UNAVAILABLE);
    case 4:
        return openpak_tr(d->auth ? STR_DIAG_VAL_REACHED : STR_DIAG_VAL_UNAVAILABLE);
    case 5:
    case 6:
        return openpak_tr(d->udp_error ? STR_DIAG_VAL_PROBE_ERROR
                                       : ports[(d->replies >> (2 * (row - 5))) & 3]);
    default:
        return openpak_tr(d->changed ? STR_DIAG_VAL_VARIES
                          : d->replies == 15 ? STR_DIAG_VAL_STABLE : STR_DIAG_VAL_INCONCLUSIVE);
    }
}

const char *diag_advice_ui(const diagnostics *d) {
    if (!d->enabled)
        return openpak_tr(STR_DIAG_ADV_INACTIVE);
    if (d->reboot)
        return openpak_tr(STR_DIAG_ADV_REBOOT);
    if (!d->hosts_ok)
        return openpak_tr(STR_DIAG_ADV_HOSTS);
    if (d->cert == CERT_INACTIVE)
        return openpak_tr(STR_DIAG_ADV_CERT_INACTIVE);
    if (d->cert != CERT_ACTIVE)
        return openpak_tr(STR_DIAG_ADV_CERT_ERR);
    if (!d->online)
        return openpak_tr(STR_DIAG_ADV_OFFLINE);
    if (d->dns != DNS_DISTINCT)
        return openpak_tr(STR_DIAG_ADV_DNS);
    if (!d->profile || !d->auth)
        return openpak_tr(STR_DIAG_ADV_SERVICES);
    if (d->udp_error)
        return openpak_tr(STR_DIAG_ADV_UDP_ERR);
    if (d->replies != 15)
        return openpak_tr(STR_DIAG_ADV_UDP_MISS);
    if (d->changed)
        return openpak_tr(STR_DIAG_ADV_NAT);
    return openpak_tr(STR_DIAG_ADV_PASS);
}
#endif

// Only fixed labels and categorical results leave the test. No raw errors or addresses.
void diag_report(const diagnostics *d, char *out, size_t cap) {
    int n = snprintf(out, cap, "Switch Patcher %s\n", OPENPAK_VERSION);
    for (int i = 0; i < DIAG_ROWS && n >= 0 && (size_t)n < cap; i++) {
        int added = snprintf(out + n, cap - n, "%s: %s\n", diag_labels[i], diag_value(d, i));
        if (added < 0)
            break;
        n += added;
    }
}

static uint32_t resolve(const char *name) {
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *list = NULL;
    if (getaddrinfo(name, NULL, &hints, &list) != 0 || !list)
        return 0;
    uint32_t ip = ((struct sockaddr_in *)list->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(list);
    return ntohl(ip);
}

static enum dns_result classify(uint32_t a, uint32_t b) {
    if (!a || !b)
        return DNS_FAILED;
    if ((a >> 24) == 127 || (b >> 24) == 127)
        return DNS_BLOCKED;
    return a == b ? DNS_SAME : DNS_DISTINCT;
}

// All four destinations share one source socket. Never send to a DNS answer.
// Type 1 returns the external port and address seen by that particular endpoint.
static void probe(diagnostics *d, const uint32_t servers[2]) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        d->udp_error = true;
        return;
    }
    struct sockaddr_in dst[4] = {0};
    uint32_t request[4] = {htonl(1)}, first[2] = {0};
    for (int i = 0; i < 4; i++) {
        dst[i].sin_family = AF_INET;
        dst[i].sin_addr.s_addr = servers[i / 2];
        dst[i].sin_port = htons(i % 2 ? 10125 : 10025);
    }
    for (int round = 0; round < 2 && d->replies != 15; round++) {
        for (int i = 0; i < 4; i++) {
            if (d->replies & (1u << i))
                continue;
            if (sendto(fd, request, sizeof(request), 0, (struct sockaddr *)&dst[i], sizeof(dst[i])) !=
                sizeof(request))
                d->udp_error = true;
        }
        // Bound both the packet count and wait time, including malformed replies.
        for (int j = 0; j < 12 && d->replies != 15; j++) {
            struct pollfd p = {.fd = fd, .events = POLLIN};
            int ready = poll(&p, 1, 200);
            if (!ready) {
                if (j >= 3)
                    break;
                continue;
            }
            if (ready < 0 || !(p.revents & POLLIN)) {
                d->udp_error = true;
                break;
            }
            struct sockaddr_in src = {0};
            socklen_t len = sizeof(src);
            uint32_t reply[5];
            if (recvfrom(fd, reply, sizeof(reply), 0, (struct sockaddr *)&src, &len) != 16 ||
                reply[0] != request[0] || !reply[1] || ntohl(reply[1]) > 65535 || !reply[2])
                continue;
            for (int i = 0; i < 4; i++) {
                if (src.sin_addr.s_addr != dst[i].sin_addr.s_addr || src.sin_port != dst[i].sin_port ||
                    (d->replies & (1u << i)))
                    continue;
                if (!d->replies)
                    memcpy(first, reply + 1, sizeof(first));
                else if (memcmp(first, reply + 1, sizeof(first)))
                    d->changed = true;
                d->replies |= 1u << i;
            }
        }
    }
    close(fd);
}

static enum cert_result classify_cert(uint32_t cert_id, uint32_t status, const void *der,
                                      size_t der_size, const void *expected, size_t expected_size) {
    if (!expected || !expected_size)
        return CERT_PROBE_ERROR;
    if (cert_id != 1033 || status != 1 || !der || der_size != expected_size)
        return CERT_INACTIVE;
    return memcmp(der, expected, expected_size) == 0 ? CERT_ACTIVE : CERT_INACTIVE;
}

static uint8_t *read_ca_der(const char *path, size_t *out_size) {
    if (out_size)
        *out_size = 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n <= 0 || n > 65536 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    if (out_size)
        *out_size = (size_t)n;
    return buf;
}

#ifndef OPENPAK_HOST_TEST
static enum cert_result probe_cert(void) {
    _Static_assert(SslCaCertificateId_DSTRootCAX3 == 1033 && SslTrustedCertStatus_EnabledTrusted == 1,
                   "ssl slot constants");
    size_t ca_size = 0;
    uint8_t *ca = read_ca_der("romfs:/openpak/ca.der", &ca_size);
    if (!ca)
        return CERT_PROBE_ERROR;
    if (R_FAILED(sslInitialize(1))) {
        free(ca);
        return CERT_PROBE_ERROR;
    }
    enum cert_result res = CERT_PROBE_ERROR;
    u32 id = SslCaCertificateId_DSTRootCAX3, size = 0, total = 0;
    Result rc = sslGetCertificateBufSize(&id, 1, &size);
    if (R_SUCCEEDED(rc) && size >= sizeof(SslBuiltInCertificateInfo) && size <= 1024 * 1024) {
        void *buf = calloc(1, size);
        if (buf && R_SUCCEEDED(sslGetCertificates(buf, size, &id, 1, &total))) {
            if (total == 0) {
                res = CERT_INACTIVE;
            } else if (total == 1) {
                const SslBuiltInCertificateInfo *info = buf;
                if (info->cert_size == 0) {
                    res = classify_cert(info->cert_id, info->status, NULL, 0, ca, ca_size);
                } else {
                    uintptr_t start = (uintptr_t)buf, data = (uintptr_t)info->cert_data;
                    if (data >= start && data - start <= size && info->cert_size <= size - (data - start))
                        res = classify_cert(info->cert_id, info->status, info->cert_data,
                                            (size_t)info->cert_size, ca, ca_size);
                }
            }
        }
        free(buf);
    }
    sslExit();
    free(ca);
    return res;
}

static bool reachable(const char *url, const char *key) {
    char err[128];
    size_t len;
    char *body = openpak_http_get(url, 256 * 1024, &len, err, sizeof(err));
    bool ok = body && strstr(body, key);
    free(body);
    return ok;
}

void diag_run(diagnostics *d) {
    if (!d->enabled || d->reboot)
        return;
    d->cert = probe_cert();
#ifdef OQB_UPDATER
    /* OQB Updater ya tiene abiertos los sockets y curl. */
    if (!openpak_connected())
        return;
    d->online = true;
    d->profile = reachable("https://openpak.org/api/v1/network/profile?platform=switch", "\"redirect\"");
    d->auth = reachable("https://openpak.org/api/v1/auth/config", "\"turnstile\"");
#else
    if (!openpak_connected() || R_FAILED(socketInitializeDefault()))
        return;
    d->online = true;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
        d->profile = reachable("https://openpak.org/api/v1/network/profile?platform=switch", "\"redirect\"");
        d->auth = reachable("https://openpak.org/api/v1/auth/config", "\"turnstile\"");
        curl_global_cleanup();
    }
#endif
    uint32_t a = resolve("nncs1-lp1.n.n.srv.nintendo.net");
    uint32_t b = resolve("nncs2-lp1.n.n.srv.nintendo.net");
    d->dns = classify(a, b);
    uint32_t servers[] = {inet_addr("145.241.199.19"), inet_addr("145.241.228.207")};
    probe(d, servers);
#ifndef OQB_UPDATER
    socketExit();
#endif
}
#endif
