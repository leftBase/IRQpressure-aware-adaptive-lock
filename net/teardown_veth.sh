#!/usr/bin/env bash
set -euo pipefail

# SPEC v4 §1 & §4: Cleanly remove ns_tx and veth_rx/veth_tx.

if [[ "${EUID}" -ne 0 ]]; then
    echo "FATAL: teardown_veth.sh must be run as root (sudo bash net/teardown_veth.sh)" >&2
    exit 1
fi

ip netns del ns_tx 2>/dev/null || true
ip link del veth_rx 2>/dev/null || true

echo "[teardown_veth] OK: ns_tx and veth_rx cleaned up."
