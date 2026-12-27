// SPDX-License-Identifier: AGPL-3.0-only
// Written by tools/build-fetchd.sh; do not edit by hand. system.c refuses to install a
// romfs:/openpak/system/openpak-fetchd.nsp whose sha256 is not this one, and tools/test-system.py fails
// when the two disagree, so a binary swapped without the script cannot ship.
// SOURCE_SHA256 is over openpak-fetchd's Makefile, main.json and source/*.{c,h}.
#define OPENPAK_FETCHD_SHA256 "7056b394f676a6296bf5ed6c6a555b36c9f516394e1ec159d36b551698ad37b9"
#define OPENPAK_FETCHD_SOURCE_SHA256 "476d9da1c453fa57aed90a425e50ae5119d545333bc50db51ea5ffe7ab7990c5"
