// SPDX-License-Identifier: AGPL-3.0-only
// Written by tools/build-fetchd.sh; do not edit by hand. system.c refuses to install a
// romfs:/openpak/system/openpak-fetchd.nsp whose sha256 is not this one, and tools/test-system.py fails
// when the two disagree, so a binary swapped without the script cannot ship.
// SOURCE_SHA256 is over openpak-fetchd's Makefile, main.json and source/*.{c,h}.
#define OPENPAK_FETCHD_SHA256 "4e26b982ed83641d52dde0c99afa03cf291f6781c902d46a183a36184a0a62ee"
#define OPENPAK_FETCHD_SOURCE_SHA256 "62c82edfad187451724e414be16bce969c40ea9f446a6796428dfa59226f1a7f"
