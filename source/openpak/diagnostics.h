#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum cert_result { CERT_SKIPPED, CERT_ACTIVE, CERT_INACTIVE, CERT_PROBE_ERROR };
enum dns_result { DNS_SKIPPED, DNS_FAILED, DNS_SAME, DNS_DISTINCT, DNS_BLOCKED };
typedef struct {
    bool enabled, hosts_ok, reboot, online, profile, auth, udp_error, changed;
    enum cert_result cert;
    enum dns_result dns;
    unsigned replies;
} diagnostics;

#define DIAG_ROWS 9
extern const char *const diag_labels[DIAG_ROWS];
const char *diag_value(const diagnostics *d, int row);
const char *diag_advice(const diagnostics *d);
// Localized variants for on-screen display; diag_report() keeps canonical English.
const char *diag_label_ui(int row);
const char *diag_value_ui(const diagnostics *d, int row);
const char *diag_advice_ui(const diagnostics *d);
void diag_run(diagnostics *d);
void diag_report(const diagnostics *d, char *out, size_t cap);
