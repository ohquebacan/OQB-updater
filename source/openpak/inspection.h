// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

typedef enum { CHECK_OK, CHECK_INFO, CHECK_REVIEW, CHECK_FIX } CheckLevel;
typedef struct {
    CheckLevel level;
    const char *label, *path, *detail, *advice;
} SdCheck;

// Shared with the standalone inspector. No recovery, backup or install calls.
SdCheck inspect_stock(void);
SdCheck inspect_boot(void);
SdCheck inspect_overlay(void);
SdCheck inspect_package(void);
