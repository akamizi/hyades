#!/bin/sh
# SPDX-License-Identifier: EUPL-1.2
# After a package is installed on a clean system: every library is found, and
# the program starts, without a screen, and is still running after 5 seconds.
set -u
missing=$(ldd /usr/lib/grumpydove/bin/grumpydove | grep -c "not found")
if [ "$missing" -ne 0 ]; then
    ldd /usr/lib/grumpydove/bin/grumpydove | grep "not found"
    echo "try_installed: $missing libraries missing"
    exit 1
fi
cd /tmp && HOME=/tmp QT_QPA_PLATFORM=offscreen timeout 5 grumpydove >/tmp/grumpydove.out 2>&1
code=$?
if [ "$code" -ne 124 ]; then
    cat /tmp/grumpydove.out
    echo "try_installed: grumpydove ended with $code before 5 seconds"
    exit 1
fi
echo "try_installed: all libraries found, still running after 5 seconds"
