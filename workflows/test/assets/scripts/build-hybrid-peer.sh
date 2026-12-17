#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

# The static provider disables sockets. Build the independent s_server peer
# from the same pinned release with socket support and no shared libraries.
archive="${RUNNER_TEMP:?Select the runner temporary directory}/openssl-3.5.10.tar.gz"
printf '%s  %s\n' 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03 "$archive" |
    sha256sum --check

peer="$RUNNER_TEMP/hybrid-peer"
mkdir "$peer"
tar -xf "$archive" --strip-components=1 -C "$peer"
cd "$peer"
./Configure linux-x86_64 no-shared no-tests --openssldir=/etc/ssl
make -j2 -s build_generated
make -j2 -s apps/openssl
