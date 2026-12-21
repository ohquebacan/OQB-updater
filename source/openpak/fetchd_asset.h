// SPDX-License-Identifier: AGPL-3.0-only
// Written by tools/build-fetchd.sh; do not edit by hand. system.c refuses to install a
// romfs:/openpak/system/openpak-fetchd.nsp whose sha256 is not this one, and tools/test-system.py fails
// when the two disagree, so a binary swapped without the script cannot ship.
// SOURCE_SHA256 is over openpak-fetchd's Makefile, main.json and source/*.{c,h}.
#define OPENPAK_FETCHD_SHA256 "823ed9f7b04ca31cb4b539fb2e78126e822882e2c14cd88038794b9f7778e064"
#define OPENPAK_FETCHD_SOURCE_SHA256 "342137ec8f21d3080319556989bf2386defa34950589f5a7796ea37825c0d606"
