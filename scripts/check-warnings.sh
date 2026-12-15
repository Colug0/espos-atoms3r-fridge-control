#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Thomas Christoffel
# SPDX-License-Identifier: Apache-2.0
#
# The warning gate CI runs (.github/workflows/ci.yml, "fail on build
# warnings"), for a local build log: scripts/check-warnings.sh build.log
set -euo pipefail
log="${1:-build.log}"
found=$(sed 's/\x1b\[[0-9;]*[mK]//g' "$log" | awk '
  function flush() {
    gsub(/[ \t]+/, " ", text)
    if (text !~ /generating a development RSA-3072 signing key/ &&
        text !~ /tools\/cmake\/build\.cmake:[0-9]+ \(message\): Call Stack/ &&
        text !~ /Missing kconfig option\. Re-run the build process/ &&
        text !~ /Private include directory .* belongs to component (esp_wifi|wpa_supplicant) but is being used by component (wpa_supplicant|esp_wifi)\./) print text
    pending = 0
  }
  /CMake (Deprecation )?Warning/ { if (pending) flush(); pending = 1; text = $0; n = 0; next }
  /warning:/ { if (pending) flush(); print; next }
  pending { text = text " " $0; if (++n == 4) flush(); next }
  END { if (pending) flush() }
')
if [ -n "$found" ]; then
  printf '%s\n' "$found"
  echo "build has warnings" >&2
  exit 1
fi
echo "no build warnings"
